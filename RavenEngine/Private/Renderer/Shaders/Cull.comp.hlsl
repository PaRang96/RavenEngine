#include "Cull.hlsli"

// Every view but the camera's late list (CullLate.comp.hlsl). The early list reads the marks the last late list left
// (docs/CrowdsDesign.md, section 21).
[[vk::binding(RAVEN_SCENE_SEEN, 0)]] StructuredBuffer<uint> Seen;

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint slot = id.x;
	if (slot >= Cull.ObjectCount)
		return;
	RavenCullBox box;
	if (!RavenCullInView(slot, box) || (Cull.Phase == RAVEN_OCCLUSION_EARLY && Seen[slot] == 0u))
		return;
	RavenCullAppend(slot, box);
}
