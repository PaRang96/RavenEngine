// The probe update's first pass (docs/GlobalIlluminationDesign.md, T3, T5, G2): one group per updated probe, one thread
// per ray. Each ray goes through the scene from where the probe is placed (GI-G step 2) by the tracer contract
// (Raven/SceneTrace.hlsli) and brings back the light VoxelLight.hlsli gives it. The blend pass turns the rays into the
// probe's maps, its placement and where it traces from next.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
// The frame's local lights: those reaching the view, then those reaching only the probe grids (G4).
[[vk::binding(1, 1)]] StructuredBuffer<RavenLightData> RavenLights;

#include "Raven/SceneTrace.hlsli"
#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"
#include "VoxelLight.hlsli"

[numthreads(RAVEN_PROBE_RAYS, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const uint index = RavenProbeIndex(cascade, slot);
	const RavenProbeState state = RavenDecodeProbeState(RavenProbeStates[index]);
	const float spacing = RavenFrameData.ProbeCascades[cascade].w;
	const float3 origin = (float3(RavenProbeCell(cascade, slot)) + RavenProbeTracedOffset(state, index)) * spacing;
	const float3 direction = RavenProbeRayDirection(ray, RavenProbeUpdate.Rotation);
	const RavenSceneHit hit = RavenTraceScene(RavenSceneRayFrom(origin, direction, RAVEN_VOXEL_TRACE_LIMIT));
	// A probe inside geometry sees nothing but its inside: every ray stops where it starts. The blend switches it off
	// instead of lighting it (GI-G step 1).
	if (hit.Inside)
	{
		RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(0.0, 0.0, 0.0, RavenProbeInsideRay);
		return;
	}
	// A probe's first update takes no bounced light: until every probe around a surface was updated once, the ones that
	// were may all be behind a wall, and the light they give, however little they count, would be the only light there. A
	// closed room then filled with the daylight outside and took hundreds of frames to lose it.
	const bool bounce = state.History != 0u;
	// The sky blurred about as much as one ray of an update stands for.
	const float3 radiance = hit.Hit ? RavenVoxelHitLight(origin, direction, hit, bounce) : RavenVoxelSky(direction, RavenVoxelSkyBlur);
	RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(radiance, hit.Distance);
}
