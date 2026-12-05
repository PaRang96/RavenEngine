#include "Raven/Material.hlsli"

// Debug view: edges drawn as lines over the shaded image (docs/HotReloadDesign.md, H3).
// Dark lines on light materials and light lines on dark ones keep every edge visible.
RavenSceneOutput PSMain(RavenFragmentInput input)
{
	const float luminance = RavenLuminance(RavenSampleBaseColor(input).rgb);
	return RavenOutput(input, float4((luminance > 0.5 ? 0.05 : 0.95).xxx, 1.0));
}
