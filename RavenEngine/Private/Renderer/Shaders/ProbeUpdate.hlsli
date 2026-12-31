// What the probe update's two passes share (docs/GlobalIlluminationDesign.md, T3, G2): each traced ray's light and
// distance, and the frame's updates, which VulkanProbes::UpdateConstants mirrors.
#ifndef RAVEN_PROBE_UPDATE_HLSLI
#define RAVEN_PROBE_UPDATE_HLSLI

#include "Raven/Limits.hlsli"

// RAVEN_PROBE_RAYS rays per update, in update order: RGB the light arriving along the ray in cd/m², W how far it went
// (RAVEN_VOXEL_TRACE_LIMIT where it saw the sky). A ray that started inside geometry has no light, and W is
// RavenProbeInsideRay (GI-G step 1).
[[vk::binding(RAVEN_PROBE_RAY_BINDING, RAVEN_PROBE_SET)]] RWStructuredBuffer<float4> RavenProbeRays;
// A ray's W where it started inside geometry: below every distance.
static const float RavenProbeInsideRay = -1.0;
// Each probe's state word (RavenProbeState), by RavenProbeIndex.
[[vk::binding(RAVEN_PROBE_STATE_BINDING, RAVEN_PROBE_SET)]] StructuredBuffer<uint> RavenProbeStates;
// Where each probe's next update traces from (GI-G step 2), by RavenProbeIndex: XYZ its offset from its grid point in
// spacings, which the blend writes for the update after. A slot whose state says New holds another cell's.
[[vk::binding(RAVEN_PROBE_MOVE_BINDING, RAVEN_PROBE_SET)]] RWStructuredBuffer<float4> RavenProbeMoves;

// The offset an update traces a probe from, in spacings: where the last blend moved it, or its grid point for a cell
// it has not traced.
float3 RavenProbeTracedOffset(RavenProbeState state, uint index)
{
	return state.New ? float3(0.0, 0.0, 0.0) : RavenProbeMoves[index].xyz;
}

struct RavenProbeUpdateConstants
{
	// Per range: X its cascade, Y its first slot, Z how many slots in turn from there (wrapping), W its first update.
	uint4 Ranges[RAVEN_PROBE_CASCADES];
	// The rays' rotation this frame, as three rows.
	float4 Rotation[3];
	// X: the frame's update count.
	uint4 Settings;
};
[[vk::push_constant]] RavenProbeUpdateConstants RavenProbeUpdate;

// The cascade and slot an update index refreshes.
void RavenUpdatedProbe(uint update, out uint cascade, out int3 slot)
{
	cascade = 0;
	uint index = 0;
	for (uint range = 0; range < RAVEN_PROBE_CASCADES; ++range)
	{
		const uint4 entry = RavenProbeUpdate.Ranges[range];
		if (update >= entry.w && update < entry.w + entry.z)
		{
			cascade = entry.x;
			index = (entry.y + update - entry.w) % RavenProbesPerCascade;
		}
	}
	slot = RavenProbeSlot(index);
}

#endif
