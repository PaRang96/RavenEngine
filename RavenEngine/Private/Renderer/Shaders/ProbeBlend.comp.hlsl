// The probe update's second pass (docs/GlobalIlluminationDesign.md, T2, T3, G2): one group per updated probe. Each texel
// of its light map averages the rays' light by the cosine to the texel's direction; each texel of its distance map
// averages the rays' distances, and their squares, by a sharper lobe. Both blend into what the probe held: the mean of
// its updates since a change reset it, then RAVEN_PROBE_HYSTERESIS (RavenProbeKeep, G6); or replace it where the slot
// held another cell's probe or none. Then each map is written
// with its border, the octahedral map's neighbours across its edges, so filtered reads stay inside the tile. A probe
// inside geometry (G8) is written switched off instead, at once: being inside is a fact about the voxel copy, not a
// noisy estimate to average.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"

[[vk::binding(RAVEN_PROBE_IRRADIANCE_BINDING, RAVEN_PROBE_SET)]] [[vk::image_format("rgba16f")]]
RWTexture2D<float4> IrradianceAtlas;
// Two halves per texel, the mean distance and its square; shading reads the same image as R16G16_SFLOAT.
[[vk::binding(RAVEN_PROBE_DISTANCE_BINDING, RAVEN_PROBE_SET)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> DistanceAtlas;

// How sharply a distance texel favours the rays nearest its direction: a cosine to this power. DDGI uses 50 with 256
// rays; with 64 a wider lobe still reaches a ray from every texel.
static const float DistanceSharpness = 20.0;
// The most light a probe stores: half precision holds up to 65504.
static const float LightLimit = 6.0e4;

groupshared float4 RayLight[RAVEN_PROBE_RAYS];
groupshared float3 RayDirection[RAVEN_PROBE_RAYS];
groupshared float4 Irradiance[RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE];
groupshared float2 Distance[RAVEN_PROBE_DISTANCE * RAVEN_PROBE_DISTANCE];

// The interior texel a tile texel copies: itself inside, and across the octahedral map's edge on the border.
int2 BorderSource(int2 texel, int size)
{
	int2 inner = texel - 1;
	if (inner.x < 0 || inner.x >= size)
		inner.y = size - 1 - inner.y;
	if (inner.y < 0 || inner.y >= size)
		inner.x = size - 1 - inner.x;
	return clamp(inner, 0, size - 1);
}

float3 TexelDirection(uint index, uint size)
{
	const float2 texel = float2(index % size, index / size) + 0.5;
	return RavenOctahedralDecode(texel / size * 2.0 - 1.0);
}

[numthreads(RAVEN_PROBE_BLEND_GROUP, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const int3 cell = RavenProbeCell(cascade, slot);
	const float tag = RavenProbeTag(cell);
	const uint2 tile = RavenProbeTile(cascade, slot);
	const uint2 irradianceCorner = tile * RavenIrradianceTile;
	const uint2 distanceCorner = tile * RavenDistanceTile;
	// Distances past two spacings count as two: the visibility test only needs to reach the neighbouring probes.
	const float limit = 2.0 * RavenFrameData.ProbeCascades[cascade].w;
	// The slot keeps its light only where it held this cell's probe, switched on, and keeps less of it after a reset. A
	// probe switched off until now starts again (G8).
	const uint firstDistance = DistanceAtlas[distanceCorner + 1];
	const bool wasOff = RavenProbeOff(float2(f16tof32(firstDistance), f16tof32(firstDistance >> 16)));
	const bool held = RavenProbeHolds(IrradianceAtlas[irradianceCorner + 1].a, cell) && !wasOff;
	const float keep = held ? RavenProbeKeep(RavenDecodeProbeState(RavenProbeStates[RavenProbeIndex(cascade, slot)])) : 0.0;

	if (thread < RAVEN_PROBE_RAYS)
	{
		RayLight[thread] = RavenProbeRays[group.x * RAVEN_PROBE_RAYS + thread];
		RayDirection[thread] = RavenProbeRayDirection(thread, RavenProbeUpdate.Rotation);
	}
	GroupMemoryBarrierWithGroupSync();
	// Every ray of a probe starts at the probe, so the first ray's mark stands for all of them (ProbeTrace.comp.hlsl).
	const bool inside = RayLight[0].w < 0.0;

	if (inside)
	{
		Distance[thread] = RavenProbeOffMoments;
		if (thread < RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE)
			Irradiance[thread] = float4(0.0, 0.0, 0.0, tag);
	}
	else
	{
		const float3 direction = TexelDirection(thread, RAVEN_PROBE_DISTANCE);
		float2 sum = 0.0;
		float weights = 0.0;
		for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
		{
			const float weight = pow(saturate(dot(direction, RayDirection[ray])), DistanceSharpness);
			const float distance = min(RayLight[ray].w, limit);
			sum += weight * float2(distance, distance * distance);
			weights += weight;
		}
		const uint2 inner = uint2(thread % RAVEN_PROBE_DISTANCE, thread / RAVEN_PROBE_DISTANCE);
		const uint previous = DistanceAtlas[distanceCorner + 1 + inner];
		const float2 before = float2(f16tof32(previous), f16tof32(previous >> 16));
		const float2 traced = weights > 1.0e-4 ? sum / weights : before;
		Distance[thread] = held ? lerp(traced, before, keep) : (weights > 1.0e-4 ? traced : float2(limit, limit * limit));
	}
	if (!inside && thread < RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE)
	{
		const float3 direction = TexelDirection(thread, RAVEN_PROBE_IRRADIANCE);
		// The light, and the share of rays that left the copy and saw the sky (G3).
		float4 sum = 0.0;
		float weights = 0.0;
		for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
		{
			const float weight = saturate(dot(direction, RayDirection[ray]));
			sum += weight * float4(RayLight[ray].rgb, RayLight[ray].w >= RAVEN_VOXEL_TRACE_LIMIT ? 1.0 : 0.0);
			weights += weight;
		}
		const uint2 inner = uint2(thread % RAVEN_PROBE_IRRADIANCE, thread / RAVEN_PROBE_IRRADIANCE);
		const float4 stored = IrradianceAtlas[irradianceCorner + 1 + inner];
		const float4 before = float4(stored.rgb, RavenProbeSky(stored.a, cell));
		const float4 traced = weights > 1.0e-4 ? sum / weights : before;
		const float4 blended = lerp(traced, before, keep);
		// Below half precision's largest value, so no probe turns infinite and spreads through the bounces.
		Irradiance[thread] = float4(min(blended.rgb, LightLimit), tag + RavenProbeSkyScale * blended.a);
	}
	GroupMemoryBarrierWithGroupSync();

	for (uint index = thread; index < RavenDistanceTile * RavenDistanceTile; index += RAVEN_PROBE_BLEND_GROUP)
	{
		const int2 texel = int2(index % RavenDistanceTile, index / RavenDistanceTile);
		const int2 source = BorderSource(texel, RAVEN_PROBE_DISTANCE);
		const float2 moments = Distance[source.y * RAVEN_PROBE_DISTANCE + source.x];
		DistanceAtlas[distanceCorner + uint2(texel)] = f32tof16(moments.x) | (f32tof16(moments.y) << 16);
	}
	if (thread < RavenIrradianceTile * RavenIrradianceTile)
	{
		const int2 texel = int2(thread % RavenIrradianceTile, thread / RavenIrradianceTile);
		const int2 source = BorderSource(texel, RAVEN_PROBE_IRRADIANCE);
		IrradianceAtlas[irradianceCorner + uint2(texel)] = Irradiance[source.y * RAVEN_PROBE_IRRADIANCE + source.x];
	}
}
