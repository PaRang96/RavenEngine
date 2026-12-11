// The probe grids (docs/GlobalIlluminationDesign.md, T1, T2, G2): where the probes are, how their atlases are laid out
// and the light they give a point. Engine-internal, as Shadows.hlsli is: a program includes it after declaring the frame
// uniform (RavenFrameData) and the bindless textures it reads.
//
// Each cascade's probes sit on its spacing's grid in the world and stay there while the grid scrolls with the camera:
// a probe's slot is its cell wrapped into the grid, so the probes the grid keeps keep their light, and the slots it
// gives up take the cells it gains. A probe's light holds a tag in alpha, 1 plus the parity of how many grids its cell
// lies from the world's origin along each axis; a slot whose tag does not match its cell's holds another cell's light,
// or none (0), and counts as missing until it is updated.
#ifndef RAVEN_PROBES_HLSLI
#define RAVEN_PROBES_HLSLI

#include "Limits.hlsli"

static const int3 RavenProbeGrid = int3(RAVEN_PROBE_GRID_X, RAVEN_PROBE_GRID_Y, RAVEN_PROBE_GRID_Z);
static const uint RavenProbesPerCascade = RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Y * RAVEN_PROBE_GRID_Z;
// Probe tiles across and down each atlas, and each tile's side in texels with its border.
static const uint2 RavenProbeTiles = uint2(RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Z, RAVEN_PROBE_GRID_Y * RAVEN_PROBE_CASCADES);
static const uint RavenIrradianceTile = RAVEN_PROBE_IRRADIANCE + 2;
static const uint RavenDistanceTile = RAVEN_PROBE_DISTANCE + 2;

// A direction's place on the octahedral map, -1 to 1 on each axis: the upper half (Z up) in the centre diamond, the
// lower half folded into the corners.
float2 RavenOctahedralEncode(float3 direction)
{
	const float3 n = direction / (abs(direction.x) + abs(direction.y) + abs(direction.z));
	const float2 signs = select(n.xy >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
	return n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * signs;
}

float3 RavenOctahedralDecode(float2 coordinates)
{
	float3 n = float3(coordinates, 1.0 - abs(coordinates.x) - abs(coordinates.y));
	if (n.z < 0.0)
		n.xy = (1.0 - abs(n.yx)) * select(n.xy >= 0.0, float2(1.0, 1.0), float2(-1.0, -1.0));
	return normalize(n);
}

// value modulo size, never negative.
int3 RavenWrap(int3 value, int3 size)
{
	return ((value % size) + size) % size;
}

// The cell of a cascade's lowest probe.
int3 RavenProbeOrigin(uint cascade)
{
	const float4 placement = RavenFrameData.ProbeCascades[cascade];
	return int3(round(placement.xyz / placement.w));
}

// A slot's coordinates in its cascade's grid: X fastest, then Y, then Z.
int3 RavenProbeSlot(uint index)
{
	return int3(index % RAVEN_PROBE_GRID_X, (index / RAVEN_PROBE_GRID_X) % RAVEN_PROBE_GRID_Y,
		index / (RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Y));
}

// The cell a slot holds this frame.
int3 RavenProbeCell(uint cascade, int3 slot)
{
	const int3 origin = RavenProbeOrigin(cascade);
	return origin + RavenWrap(slot - origin, RavenProbeGrid);
}

// The tag a probe's light carries for its cell: 1 to 8.
float RavenProbeTag(int3 cell)
{
	const int3 laps = (cell - RavenWrap(cell, RavenProbeGrid)) / RavenProbeGrid;
	const int3 bits = laps & 1;
	return 1.0 + float(bits.x + bits.y * 2 + bits.z * 4);
}

// A slot's tile in both atlases.
uint2 RavenProbeTile(uint cascade, int3 slot)
{
	return uint2(slot.x + RAVEN_PROBE_GRID_X * slot.z, cascade * RAVEN_PROBE_GRID_Y + slot.y);
}

// An update's ray: a spherical Fibonacci set turned by the update's rotation (three rows), so each update samples
// new directions and the probes' maps average them over time.
float3 RavenProbeRayDirection(uint ray, float4 rotation[3])
{
	const float golden = 2.39996323;
	const float z = 1.0 - (2.0 * ray + 1.0) / RAVEN_PROBE_RAYS;
	const float radius = sqrt(saturate(1.0 - z * z));
	const float angle = ray * golden;
	const float3 local = float3(cos(angle) * radius, sin(angle) * radius, z);
	return float3(dot(rotation[0].xyz, local), dot(rotation[1].xyz, local), dot(rotation[2].xyz, local));
}

// One probe's map in a direction, filtered between its texels; the border keeps the filter inside the tile.
float4 RavenSampleProbeTile(uint element, uint2 tile, uint tileSize, uint interior, float3 direction)
{
	const float2 atlas = float2(RavenProbeTiles * tileSize);
	const float2 texel = float2(tile * tileSize) + 1.0 + (RavenOctahedralEncode(direction) * 0.5 + 0.5) * interior;
	return RavenTextures[NonUniformResourceIndex(element)].SampleLevel(RavenSamplers[0], texel / atlas, 0.0);
}

// The light the probes give a surface at position facing normal, seen from toViewer (unit length), as the sky's
// diffuse map holds it: irradiance over pi, in cd/m². W is how much of it came from probes that hold their own cell's
// light, 0 to 1, so a caller can fall back where the grids have none. The finest cascade whose probes surround the
// point is read: its eight probes around it, each weighted by where the point lies between them, by whether the
// surface faces it, and by whether it can see the point (its distances, Chebyshev's bound as in DDGI). The point moves
// a little off the surface and toward the viewer first, so a surface does not hide itself from its probes.
float4 RavenProbeIrradiance(float3 position, float3 normal, float3 toViewer)
{
	const uint irradiance = asuint(RavenFrameData.Probes.x);
	const uint distances = asuint(RavenFrameData.Probes.y);
	if (irradiance == 0u)
		return float4(0.0, 0.0, 0.0, 0.0);
	for (uint cascade = 0; cascade < RAVEN_PROBE_CASCADES; ++cascade)
	{
		const float spacing = RavenFrameData.ProbeCascades[cascade].w;
		if (spacing <= 0.0)
			break;
		const float3 biased = position + (normal * 0.2 + toViewer * 0.8) * (0.25 * spacing);
		const float3 local = (biased - RavenFrameData.ProbeCascades[cascade].xyz) / spacing;
		if (any(local < 0.0) || any(local >= float3(RavenProbeGrid - 1)))
			continue;
		const int3 base = RavenProbeOrigin(cascade) + int3(floor(local));
		const float3 between = frac(local);
		float3 sum = 0.0;
		float weights = 0.0;
		float covered = 0.0;
		for (uint corner = 0; corner < 8; ++corner)
		{
			const int3 offset = int3(corner & 1u, (corner >> 1u) & 1u, corner >> 2u);
			const int3 cell = base + offset;
			const uint2 tile = RavenProbeTile(cascade, RavenWrap(cell, RavenProbeGrid));
			const float4 light = RavenSampleProbeTile(irradiance, tile, RavenIrradianceTile, RAVEN_PROBE_IRRADIANCE, normal);
			if (abs(light.a - RavenProbeTag(cell)) > 0.25)
				continue;
			const float3 trilinear = lerp(1.0 - between, between, float3(offset));
			const float share = trilinear.x * trilinear.y * trilinear.z;
			const float3 toProbe = float3(cell) * spacing - biased;
			const float distance = length(toProbe);
			const float3 direction = toProbe / max(distance, 1.0e-4);
			// Probes behind the surface count little; a wrapped cosine keeps some light at grazing angles.
			const float facing = (dot(direction, normal) + 1.0) * 0.5;
			float weight = facing * facing + 0.2;
			// The probe's mean distance and its square toward the point: past them, the point is likely hidden.
			const float2 moments = RavenSampleProbeTile(distances, tile, RavenDistanceTile, RAVEN_PROBE_DISTANCE,
				-direction).xy;
			if (distance > moments.x)
			{
				const float variance = abs(moments.y - moments.x * moments.x);
				const float gap = distance - moments.x;
				const float visible = variance / (variance + gap * gap);
				weight *= max(visible * visible * visible, 0.05);
			}
			weight = max(weight, 1.0e-6) * share;
			sum += light.rgb * weight;
			weights += weight;
			covered += share;
		}
		return float4(weights > 0.0 ? sum / weights : float3(0.0, 0.0, 0.0), covered);
	}
	return float4(0.0, 0.0, 0.0, 0.0);
}

#endif
