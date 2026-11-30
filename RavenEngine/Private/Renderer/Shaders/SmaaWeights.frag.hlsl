// SMAA's second pass (docs/VisualQualityDesign.md, T18): how much each edge pixel blends with its neighbours,
// from the edges' shapes and the precomputed area and search textures.
#include "Smaa.hlsli"

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float2 texcoord = position.xy * Constants.Metrics.xy;
	float2 pixcoord;
	float4 offset[3];
	SMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);
	return SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, RavenTextures[Constants.Edges],
		RavenTextures[Constants.Area], RavenTextures[Constants.Search], float4(0.0, 0.0, 0.0, 0.0));
}
