#include "Raven/Material.hlsli"

// Debug view: base color only, without lighting (docs/HotReloadDesign.md, H3).
RavenSceneOutput PSMain(RavenFragmentInput input)
{
	return RavenOutput(input, float4(RavenSampleBaseColor(input).rgb, 1.0));
}
