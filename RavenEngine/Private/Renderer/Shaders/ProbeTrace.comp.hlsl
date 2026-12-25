// The probe update's first pass (docs/GlobalIlluminationDesign.md, T3, T5, G2): one group per updated probe, one thread
// per ray. Each ray walks the voxel copy from the probe and brings back the light VoxelLight.hlsli gives it. The blend
// pass turns the rays into the probe's maps.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
// The frame's local lights: those reaching the view, then those reaching only the probe grids (G4).
[[vk::binding(1, 1)]] StructuredBuffer<RavenLightData> RavenLights;

#include "Raven/Voxels.hlsli"
#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"
#include "VoxelLight.hlsli"

[numthreads(RAVEN_PROBE_RAYS, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const float3 origin = float3(RavenProbeCell(cascade, slot)) * RavenFrameData.ProbeCascades[cascade].w;
	const float3 direction = RavenProbeRayDirection(ray, RavenProbeUpdate.Rotation);
	const RavenVoxelHit hit = RavenTraceVoxels(origin, direction, RAVEN_VOXEL_TRACE_LIMIT, RavenFrameData.VoxelLevels);
	// A probe inside a covered voxel (G8) sees nothing but that voxel's inside: every ray stops where it starts. The blend
	// switches it off (RavenProbeOff) from this mark instead of lighting it.
	if (hit.Hit && hit.Distance <= 0.0 && RavenProbeInside(origin))
	{
		RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(0.0, 0.0, 0.0, -1.0);
		return;
	}
	// A probe's first update takes no bounced light: until every probe around a surface was updated once, the ones that
	// were may all be behind a wall, and the light they give, however little they count, would be the only light there. A
	// closed room then filled with the daylight outside and took hundreds of frames to lose it.
	const bool bounce = RavenDecodeProbeState(RavenProbeStates[RavenProbeIndex(cascade, slot)]).History != 0u;
	// The sky blurred about as much as one ray of an update stands for.
	const float3 radiance = hit.Hit ? RavenVoxelHitLight(origin, direction, hit, bounce) : RavenVoxelSky(direction, 0.6);
	RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(radiance, hit.Distance);
}
