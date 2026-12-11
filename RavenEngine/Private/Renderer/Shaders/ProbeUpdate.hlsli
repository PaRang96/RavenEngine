// What the probe update's two passes share (docs/GlobalIlluminationDesign.md, T3, G2): each traced ray's light and
// distance, and the frame's updates, which VulkanProbes::UpdateConstants mirrors.
#ifndef RAVEN_PROBE_UPDATE_HLSLI
#define RAVEN_PROBE_UPDATE_HLSLI

#include "Raven/Limits.hlsli"

// Metres a ray may go: past every level of the voxel copy, so the walk ends where the copy does. A ray that went this
// far saw the sky.
static const float RavenProbeTraceLimit = 1.0e4;

// RAVEN_PROBE_RAYS rays per update, in update order: RGB the light arriving along the ray in cd/m², W how far it went.
[[vk::binding(RAVEN_PROBE_RAY_BINDING, RAVEN_PROBE_SET)]] RWStructuredBuffer<float4> RavenProbeRays;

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
