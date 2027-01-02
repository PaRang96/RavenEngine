// The probe grids (docs/GlobalIlluminationDesign.md, T1, T2, G2): where the probes are, how their atlases are laid out
// and the light they give a point. Engine-internal, as Shadows.hlsli is: a program includes it after declaring the frame
// uniform (RavenFrameData) and the bindless textures it reads.
//
// Each cascade's probes sit on its spacing's grid in the world and stay there while the grid scrolls with the camera:
// a probe's slot is its cell wrapped into the grid, so the probes the grid keeps keep their light, and the slots it
// gives up take the cells it gains. A probe's light map holds a tag in alpha, 1 plus the parity of how many grids its
// cell lies from the world's origin along each axis, plus half of how much of the sky the probe sees around each
// direction (G3); a slot whose tag does not match its cell's holds another cell's light, or none (0), and counts as
// missing until it is updated.
//
// A probe need not sit on its grid point (GI-G steps 1 and 2). One with more than a quarter of its rays starting on or
// inside geometry is switched off, and one too near a surface moves away from it, by at most RavenProbeMoveLimit of a
// spacing; each probe's
// placement (RavenProbePlacement) says where its maps were traced from and whether it is off. Readers keep the grid
// point for the trilinear weights and the moved position for the direction and visibility toward a point, as DDGI does.
#ifndef RAVEN_PROBES_HLSLI
#define RAVEN_PROBES_HLSLI

#include "Common.hlsli"
#include "Equirect.hlsli"
#include "Limits.hlsli"
#include "VoxelLevels.hlsli"

static const int3 RavenProbeGrid = int3(RAVEN_PROBE_GRID_X, RAVEN_PROBE_GRID_Y, RAVEN_PROBE_GRID_Z);
static const uint RavenProbesPerCascade = RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Y * RAVEN_PROBE_GRID_Z;
// Probe tiles across and down each atlas, and each tile's side in texels with its border.
static const uint2 RavenProbeTiles = uint2(RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Z, RAVEN_PROBE_GRID_Y * RAVEN_PROBE_CASCADES);
static const uint RavenIrradianceTile = RAVEN_PROBE_IRRADIANCE + 2;
static const uint RavenDistanceTile = RAVEN_PROBE_DISTANCE + 2;

// A cell's slot in its cascade's grid: the cell modulo the grid, never negative. The grid's sides are powers of two
// (Limits.hlsli), so a mask.
int3 RavenWrap(int3 cell)
{
	return cell & (RavenProbeGrid - 1);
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

// A probe's place in the state words (RAVEN_PROBE_STATE_BINDING): its cascade's, then its slot's in the order
// RavenProbeSlot reads.
uint RavenProbeIndex(uint cascade, int3 slot)
{
	return cascade * RavenProbesPerCascade + uint(slot.x + RAVEN_PROBE_GRID_X * (slot.y + RAVEN_PROBE_GRID_Y * slot.z));
}

// A probe's state word (VulkanProbes, G6), written by the CPU before the frame's update: how many updates it has blended
// since a change reset it, how many frames ago it was last updated, and whether its slot holds a cell it has not traced.
struct RavenProbeState
{
	// Updates averaged since the probe was reset, up to 255.
	uint History;
	// Frames since its last update, up to 254; 255 for a probe never updated since its cell came into the grid. The
	// probes a frame updates read 0.
	uint Age;
	// The slot took its cell since its last update, or was never updated: where it traced from before belongs to
	// another cell (RavenProbeTracedOffset).
	bool New;
};

RavenProbeState RavenDecodeProbeState(uint word)
{
	RavenProbeState state;
	state.History = word & 0xFFu;
	state.Age = (word >> 8) & 0xFFu;
	state.New = (word & 0x10000u) != 0u;
	return state;
}

// The share of what a probe held that its next update keeps: the mean of its updates since a reset, then the settled
// share. The first update holds no bounced light (ProbeTrace.comp.hlsl), so the second replaces it.
float RavenProbeKeep(RavenProbeState state)
{
	return state.History <= 1u ? 0.0 :
		min(RAVEN_PROBE_HYSTERESIS, float(state.History) / float(state.History + 1u));
}

// Where a probe's maps were traced from and whether it is switched off (GI-G steps 1 and 2): the blend writes one texel
// per probe tile (RAVEN_PROBE_PLACEMENT_BINDING) and readers load it through the bindless array, after the tag in its
// light map says the slot holds the cell (a slot that took another cell holds a placement that is not its own).
struct RavenProbePlacement
{
	// From the grid point, in spacings.
	float3 Offset;
	// Too many of its rays started on or inside geometry (ProbeBlend.comp.hlsl, TouchingShare): it gives no light, and
	// readers share its part among the cascade's other probes.
	bool Off;
};

// The placement texel's alpha for a probe switched off; 0 for one on.
static const float RavenProbeOffMark = 1.0;
// The farthest a probe moves from its grid point, in spacings: under half, so it stays nearer its own point than any
// other, as DDGI's 0.45.
static const float RavenProbeMoveLimit = 0.45;
// How far from its grid point a probe counts as moved, in spacings (the probe states view).
static const float RavenProbeMovedOffset = 0.01;

RavenProbePlacement RavenDecodeProbePlacement(float4 texel)
{
	RavenProbePlacement placement;
	placement.Offset = texel.xyz;
	placement.Off = texel.w >= 0.5 * RavenProbeOffMark;
	return placement;
}

// A slot's placement, through the bindless array (the frame's ProbePlacements).
RavenProbePlacement RavenLoadProbePlacement(uint2 tile)
{
	const uint element = asuint(RavenFrameData.ProbePlacements.x);
	return RavenDecodeProbePlacement(RavenTextures[element].Load(int3(tile, 0)));
}

// The most clearance a probe needs, in spacings: well under RavenProbeMoveLimit, so a probe in coarse voxels still has
// room to move.
static const float RavenProbeClearanceLimit = 0.25;

// How near a surface a probe may be, in metres (GI-G step 2): the voxel size where it is, finer than which the copy
// cannot place a surface, and at most RavenProbeClearanceLimit of its spacing. 0 outside every level, where its rays
// meet nothing near it.
float RavenProbeClearance(float3 position, float spacing)
{
	return min(RavenVoxelSizeAt(position, RavenFrameData.VoxelLevels), RavenProbeClearanceLimit * spacing);
}

// The cell a slot holds this frame.
int3 RavenProbeCell(uint cascade, int3 slot)
{
	const int3 origin = RavenProbeOrigin(cascade);
	return origin + RavenWrap(slot - origin);
}

// The tag a probe's light carries for its cell: 1 to 8.
float RavenProbeTag(int3 cell)
{
	// The grid's sides are powers of two: the laps' lowest bit is the bit above the slot's.
	const int3 bits = int3((cell & RavenProbeGrid) != 0);
	return 1.0 + float(bits.x + bits.y * 2 + bits.z * 4);
}

// How much of a light map's alpha the sky's share takes, above the tag (G3). Under 1, so a tag is still told apart.
static const float RavenProbeSkyScale = 0.5;

// Whether a light map texel's alpha belongs to the cell's probe.
bool RavenProbeHolds(float alpha, int3 cell)
{
	return abs(alpha - 0.5 * RavenProbeSkyScale - RavenProbeTag(cell)) < 0.5;
}

// The share of the sky a held texel's alpha carries, 0 to 1.
float RavenProbeSky(float alpha, int3 cell)
{
	return saturate((alpha - RavenProbeTag(cell)) / RavenProbeSkyScale);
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

// Where a direction falls inside a tile with interior texels, from the tile's corner: past the one-texel border.
float2 RavenProbeTileOffset(uint interior, float3 direction)
{
	return 1.0 + (RavenOctahedralEncode(direction) * 0.5 + 0.5) * interior;
}

// One probe's map at an offset in its tile (RavenProbeTileOffset), filtered between its texels; the border keeps the
// filter inside the tile. The atlases' elements come from the frame uniform, the same for every invocation.
float4 RavenSampleProbeTileAt(uint element, uint2 tile, uint tileSize, float2 offset)
{
	const float2 atlas = float2(RavenProbeTiles * tileSize);
	return RavenTextures[element].SampleLevel(RavenSamplers[0], (float2(tile * tileSize) + offset) / atlas, 0.0);
}

// One probe's map in a direction.
float4 RavenSampleProbeTile(uint element, uint2 tile, uint tileSize, uint interior, float3 direction)
{
	return RavenSampleProbeTileAt(element, tile, tileSize, RavenProbeTileOffset(interior, direction));
}

// The light the probes give a surface (RavenProbeIrradiance).
struct RavenProbeLight
{
	// Irradiance over pi, in cd/m², as the sky's diffuse map holds it.
	float3 Irradiance;
	// How much of the sky the probes see around the surface's normal, 0 to 1 (G3).
	float Sky;
	// How much of it came from probes that hold their own cell's light, 0 to 1, so a caller can fall back where the
	// grids have none.
	float Covered;
};

// One cascade's light at a point already moved off its surface (RavenProbeIrradiance): its eight probes around the
// point, each weighted by where the point lies between them, by whether the surface faces it, and by whether it can
// see the point (its distances, Chebyshev's bound as in DDGI). The weights between them come from the grid points; the
// direction and distance toward the point from where each probe was traced (its placement). A probe switched off is
// left out and its part shared among the others (G8, GI-G step 1); where all are off, the cascade covers nothing. The
// point must lie inside the cascade's grid.
RavenProbeLight RavenProbeCascadeLight(uint cascade, float3 biased, float3 normal)
{
	const float spacing = RavenFrameData.ProbeCascades[cascade].w;
	const uint irradiance = asuint(RavenFrameData.Probes.x);
	const uint distances = asuint(RavenFrameData.Probes.y);
	const float3 local = (biased - RavenFrameData.ProbeCascades[cascade].xyz) / spacing;
	const int3 base = RavenProbeOrigin(cascade) + int3(floor(local));
	const float3 between = frac(local);
	// Every probe's light map is read in the normal's direction.
	const float2 lightOffset = RavenProbeTileOffset(RAVEN_PROBE_IRRADIANCE, normal);
	float4 sum = 0.0;
	float weights = 0.0;
	RavenProbeLight result;
	result.Covered = 0.0;
	for (uint corner = 0; corner < 8; ++corner)
	{
		const int3 offset = int3(corner & 1u, (corner >> 1u) & 1u, corner >> 2u);
		const int3 cell = base + offset;
		const uint2 tile = RavenProbeTile(cascade, RavenWrap(cell));
		const float4 light = RavenSampleProbeTileAt(irradiance, tile, RavenIrradianceTile, lightOffset);
		if (!RavenProbeHolds(light.a, cell))
			continue;
		const float3 trilinear = lerp(1.0 - between, between, float3(offset));
		const float share = trilinear.x * trilinear.y * trilinear.z;
		result.Covered += share;
		// A probe switched off gives nothing (G8, GI-G step 1); the cascade's other probes share its part.
		const RavenProbePlacement placement = RavenLoadProbePlacement(tile);
		if (placement.Off)
			continue;
		const float3 toProbe = (float3(cell) + placement.Offset) * spacing - biased;
		const float distance = length(toProbe);
		const float3 direction = toProbe / max(distance, 1.0e-4);
		// The probe's mean distance and its square toward the point: past them, the point is likely hidden.
		const float2 moments = RavenSampleProbeTile(distances, tile, RavenDistanceTile, RAVEN_PROBE_DISTANCE,
			-direction).xy;
		// Probes behind the surface count little; a wrapped cosine keeps some light at grazing angles.
		const float facing = (dot(direction, normal) + 1.0) * 0.5;
		float weight = facing * facing + 0.2;
		if (distance > moments.x)
		{
			// At least a tenth of the spacing squared: where a probe's rays all go about as far, the bound falls off within
			// centimetres, and a floor shows each probe's edge as a patch.
			const float variance = max(abs(moments.y - moments.x * moments.x), 0.01 * spacing * spacing);
			const float gap = distance - moments.x;
			const float visible = variance / (variance + gap * gap);
			weight *= visible * visible * visible;
		}
		// Below 0.2 a weight falls steeply, as DDGI's do (G8): a probe the point is hidden from counts for almost nothing
		// beside one that sees it, where a floor would let light through a thin wall.
		weight = max(weight, 1.0e-6);
		if (weight < 0.2)
			weight *= weight * weight / 0.04;
		weight *= share;
		sum += float4(light.rgb, RavenProbeSky(light.a, cell)) * weight;
		weights += weight;
	}
	// Where every probe around the point is switched off, the coarser cascades give the light instead.
	if (weights <= 0.0)
		result.Covered = 0.0;
	const float4 mean = weights > 0.0 ? sum / weights : float4(0.0, 0.0, 0.0, 0.0);
	result.Irradiance = mean.rgb;
	result.Sky = mean.a;
	return result;
}

// The light the probes give a surface at position facing normal, seen from toViewer (unit length). The finest cascade
// whose probes surround the point is read, and within a cell of its edge faded into the next, so the cascades show no
// seam; where its probes are missing, or all eight around the point are switched off, the next fills in (GI-G step 4).
// The point moves off the surface and toward the viewer first, so a surface does not hide itself from its probes: by a
// quarter of the cascade's spacing, and by at least one voxel of the copy where the point lies (GI-G step 3), since the
// probes' distances end at the voxel that holds the surface, which reaches up to a voxel past it. That scale is split
// between the normal (a fifth) and the viewer (the rest), so straight off the surface the point moves 0.2 to 1 of it,
// by the view's angle. Each cascade's grid is placed as its level is, so the quarter spacing is the larger nearly
// everywhere; the voxel decides near a grid's edge, where the levels' coarser steps leave the next level's voxels
// inside it.
RavenProbeLight RavenProbeIrradiance(float3 position, float3 normal, float3 toViewer)
{
	RavenProbeLight result;
	result.Irradiance = 0.0;
	result.Sky = 1.0;
	result.Covered = 0.0;
	if (asuint(RavenFrameData.Probes.x) == 0u)
		return result;
	const float voxel = RavenVoxelSizeAt(position, RavenFrameData.VoxelLevels);
	float remaining = 1.0;
	for (uint cascade = 0; cascade < RAVEN_PROBE_CASCADES && remaining > 1.0e-3; ++cascade)
	{
		const float spacing = RavenFrameData.ProbeCascades[cascade].w;
		if (spacing <= 0.0)
			break;
		const float3 biased = position + (normal * 0.2 + toViewer * 0.8) * max(0.25 * spacing, voxel);
		const float3 local = (biased - RavenFrameData.ProbeCascades[cascade].xyz) / spacing;
		const float3 room = min(local, float3(RavenProbeGrid - 1) - local);
		const float inside = min(room.x, min(room.y, room.z));
		if (inside <= 0.0)
			continue;
		// Full weight a cell in from the edge; the rest, and what its missing probes cannot give, left to the coarser
		// cascades.
		const float share = remaining * saturate(inside);
		const RavenProbeLight light = RavenProbeCascadeLight(cascade, biased, normal);
		result.Irradiance += light.Irradiance * light.Covered * share;
		result.Sky += (light.Sky - 1.0) * light.Covered * share;
		result.Covered += light.Covered * share;
		remaining -= share * light.Covered;
	}
	// Irradiance and sky as averages over the probes that held light; covered as their share.
	if (result.Covered > 0.0)
	{
		result.Irradiance /= result.Covered;
		result.Sky = 1.0 + (result.Sky - 1.0) / result.Covered;
	}
	return result;
}

// The sky's diffuse light along a direction: its diffuse map, or the even sky before the maps exist.
float3 RavenSkyDiffuse(float3 direction)
{
	const uint diffuseMap = asuint(RavenFrameData.Environment.y);
	return asuint(RavenFrameData.Environment.x) != 0u ? RavenSampleEquirect(diffuseMap, direction, 0.0) :
		RavenFrameData.SkyLuminance.rgb;
}

// The grids' light for a surface at position facing along normal (RavenProbeIrradiance), the sky's where they hold
// none, in rgb, with the sky's share of it in alpha.
float4 RavenProbeOrSkyIrradiance(float3 position, float3 normal, float3 toViewer)
{
	const RavenProbeLight probes = RavenProbeIrradiance(position, normal, toViewer);
	return float4(lerp(RavenSkyDiffuse(normal), probes.Irradiance, probes.Covered), lerp(1.0, probes.Sky, probes.Covered));
}

#endif
