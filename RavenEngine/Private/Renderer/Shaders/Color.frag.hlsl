#include "Raven/Material.hlsli"

// Set by the engine's overdraw pipelines (docs/VisualQualityDesign.md, V10, T14): each fragment that survives the
// cut-out discard adds one to its pixel's count instead of shading.
[[vk::constant_id(1)]] const bool RavenOverdraw = false;

RavenSceneOutput PSMain(RavenFragmentInput input)
{
	if (RavenOverdraw)
	{
		RavenClipAlpha(input, RavenMaterialAlpha(input));
		return RavenOutput(input, float4(1.0, 1.0, 1.0, 1.0));
	}
	const RavenSurface surface = RavenGetSurface(input);
	RavenClipAlpha(input, surface.Alpha);
	return RavenOutput(input, float4(RavenShade(input, surface), 1.0));
}
