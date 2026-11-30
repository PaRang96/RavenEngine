#include "Raven/Material.hlsli"

RavenSceneOutput PSMain(RavenFragmentInput input)
{
	const RavenSurface surface = RavenGetSurface(input);
	RavenClipAlpha(input, surface.Alpha);
	return RavenOutput(input, float4(RavenShade(input, surface), 1.0));
}
