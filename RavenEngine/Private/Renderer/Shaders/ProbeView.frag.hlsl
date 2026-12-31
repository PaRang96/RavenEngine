// The probe view (F7; docs/GlobalIlluminationDesign.md, T8, G2): the shaded scene with every probe drawn as a small
// sphere lit by its own map, so each shows the light it holds from every side. Each cascade's spheres are found by
// walking its grid's cells along the pixel's ray, one probe at each cell's centre; a coarser cascade's probes inside a
// finer cascade's grid are left out. A probe that holds no light for its cell yet shows dim magenta. The spheres write
// their depth and are tested against the scene's, each where its probe was traced from (GI-G step 2): a ray finds a
// sphere through the cell around its grid point, so the part of a moved sphere outside that cell is not drawn. The
// probe age view (G6) colours the same spheres by how many frames ago each was updated: green just now, through yellow,
// to red at AgeLimit frames or more. The probe states view (GI-G step 1) colours them by their placement: grey on its
// grid point, blue moved, red switched off.
#include "Raven/Bindless.hlsli"
#include "Raven/Common.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

#include "Raven/Probes.hlsli"

// Each probe's state word (RavenProbeState), by RavenProbeIndex.
[[vk::binding(RAVEN_PROBE_STATE_BINDING, RAVEN_PROBE_SET)]] StructuredBuffer<uint> RavenProbeStates;

// VulkanProbes::ViewConstants: from clip space to world space, the inverse of the frame's view-projection, jitter
// included, and what the spheres show: 0 their light, 1 their age, 2 their state.
struct ProbeViewConstants
{
	float4 ClipToWorld[4];
	uint Shows;
	uint3 Padding;
};
[[vk::push_constant]] ProbeViewConstants Constants;

struct ProbeViewOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
	float Depth : SV_Depth;
};

// A sphere's radius, in its cascade's spacing.
static const float SphereRadius = 0.12;
// The age view's red: a probe updated this many frames ago or more, twice the longest turn high quality gives a
// cascade (16 frames).
static const float AgeLimit = 32.0;

float3 Unproject(float2 clip, float depth)
{
	const float4 world = Constants.ClipToWorld[0] * clip.x + Constants.ClipToWorld[1] * clip.y +
		Constants.ClipToWorld[2] * depth + Constants.ClipToWorld[3];
	return world.xyz / world.w;
}

ProbeViewOutput PSMain(float4 position : SV_Position)
{
	const float2 clip = position.xy * RavenFrameData.Jitter.zw * 2.0 - 1.0;
	const float3 origin = Unproject(clip, 1.0);
	const float3 direction = normalize(Unproject(clip, 0.5) - origin);
	float3 inverse;
	[unroll] for (uint component = 0; component < 3; ++component)
		inverse[component] = 1.0 / (abs(direction[component]) > 1.0e-6 ? direction[component] : 1.0e-6);
	const int3 step = int3(direction.x < 0.0 ? -1 : 1, direction.y < 0.0 ? -1 : 1, direction.z < 0.0 ? -1 : 1);

	float nearest = 1.0e30;
	uint found = RAVEN_PROBE_CASCADES;
	int3 foundCell = int3(0, 0, 0);
	float3 foundCentre = float3(0.0, 0.0, 0.0);
	float3 finerLow = float3(0.0, 0.0, 0.0);
	float3 finerHigh = float3(0.0, 0.0, 0.0);
	for (uint cascade = 0; cascade < RAVEN_PROBE_CASCADES; ++cascade)
	{
		const float spacing = RavenFrameData.ProbeCascades[cascade].w;
		if (spacing <= 0.0)
			break;
		// Each probe at the centre of a cell a spacing wide.
		const float3 low = RavenFrameData.ProbeCascades[cascade].xyz - 0.5 * spacing;
		const float3 high = low + float3(RavenProbeGrid) * spacing;
		uint axis;
		const float2 span = RavenRaySlabs(origin, inverse, low, high, axis);
		float t = max(span.x, 0.0);
		if (t < span.y && t < nearest)
		{
			const float3 start = (origin + direction * t - low) / spacing;
			int3 cell = clamp(int3(floor(start)), 0, RavenProbeGrid - 1);
			const float3 delta = abs(inverse) * spacing;
			float3 next = t + ((float3(cell) + float3(step > 0) - start) * spacing) * inverse;
			const float radius = SphereRadius * spacing;
			for (uint walk = 0; walk < RAVEN_PROBE_GRID_X + RAVEN_PROBE_GRID_Y + RAVEN_PROBE_GRID_Z; ++walk)
			{
				const float3 gridPoint = low + (float3(cell) + 0.5) * spacing;
				const bool inner = cascade > 0 && all(gridPoint > finerLow) && all(gridPoint < finerHigh);
				if (!inner)
				{
					// The sphere sits where the probe was traced from, once the slot holds its cell.
					const int3 probeCell = RavenProbeOrigin(cascade) + cell;
					const uint2 probeTile = RavenProbeTile(cascade, RavenWrap(probeCell));
					const float4 held = RavenSampleProbeTile(asuint(RavenFrameData.Probes.x), probeTile, RavenIrradianceTile,
						RAVEN_PROBE_IRRADIANCE, float3(0.0, 0.0, 1.0));
					const float3 centre = RavenProbeHolds(held.a, probeCell) ?
						gridPoint + RavenLoadProbePlacement(probeTile).Offset * spacing : gridPoint;
					const float3 offset = origin - centre;
					const float b = dot(offset, direction);
					const float h = b * b - (dot(offset, offset) - radius * radius);
					const float hitAt = -b - sqrt(max(h, 0.0));
					if (h >= 0.0 && hitAt > 0.0 && hitAt < nearest)
					{
						nearest = hitAt;
						found = cascade;
						foundCell = probeCell;
						foundCentre = centre;
					}
				}
				axis = next.x < next.y ? (next.x < next.z ? 0u : 2u) : (next.y < next.z ? 1u : 2u);
				if (next[axis] >= span.y || next[axis] >= nearest)
					break;
				cell[axis] += step[axis];
				next[axis] += delta[axis];
				// Rounding can put the last boundary a hair inside the box's exit: past the grid lies another
				// cell's slot.
				if (cell[axis] < 0 || cell[axis] >= RavenProbeGrid[axis])
					break;
			}
		}
		finerLow = low;
		finerHigh = high;
	}
	if (found == RAVEN_PROBE_CASCADES)
		discard;

	const float3 surface = origin + direction * nearest;
	const float3 normal = normalize(surface - foundCentre);
	const uint2 tile = RavenProbeTile(found, RavenWrap(foundCell));
	const float4 light = RavenSampleProbeTile(asuint(RavenFrameData.Probes.x), tile, RavenIrradianceTile,
		RAVEN_PROBE_IRRADIANCE, normal);
	const bool holds = RavenProbeHolds(light.a, foundCell);
	ProbeViewOutput output;
	output.Color = holds ? float4(light.rgb * RavenFrameData.Exposure.x, 1.0) : float4(0.3, 0.0, 0.3, 1.0);
	if (Constants.Shows == 1u && holds)
	{
		const RavenProbeState state = RavenDecodeProbeState(
			RavenProbeStates[RavenProbeIndex(found, RavenWrap(foundCell))]);
		const float age = saturate(float(state.Age) / AgeLimit);
		output.Color = float4(saturate(2.0 * age), saturate(2.0 - 2.0 * age), 0.0, 1.0) * 0.8;
	}
	if (Constants.Shows == 2u && holds)
	{
		const RavenProbePlacement placement = RavenLoadProbePlacement(tile);
		const bool moved = length(placement.Offset) > RavenProbeMovedOffset;
		// Shaded by the sphere's facing, so its shape shows.
		const float shade = 0.55 + 0.45 * saturate(dot(normal, -direction));
		output.Color = float4((placement.Off ? float3(0.9, 0.1, 0.1) : moved ? float3(0.15, 0.4, 0.95) :
			float3(0.7, 0.7, 0.7)) * shade, 1.0);
	}
	output.Motion = RavenCameraMotion;
	const float4 projected = RavenFrameData.ViewProjection[0] * surface.x + RavenFrameData.ViewProjection[1] * surface.y +
		RavenFrameData.ViewProjection[2] * surface.z + RavenFrameData.ViewProjection[3];
	output.Depth = saturate(projected.z / projected.w);
	return output;
}
