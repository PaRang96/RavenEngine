// SMAA's first pass (docs/VisualQualityDesign.md, T18): luma edges of the tone-mapped image.
#include "Smaa.hlsli"

float2 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float2 texcoord = position.xy * Constants.Metrics.xy;
	float4 offset[3];
	SMAAEdgeDetectionVS(texcoord, offset);
	return SMAALumaEdgeDetectionPS(texcoord, offset, RavenTextures[Constants.Color]);
}
