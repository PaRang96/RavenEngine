// SMAA's last pass (docs/VisualQualityDesign.md, T18): blends each pixel with its neighbours by the weights
// and writes the display image.
#include "Raven/Common.hlsli"
#include "Smaa.hlsli"

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float2 texcoord = (position.xy - float2(Constants.Origin)) * Constants.Metrics.xy;
	float4 offset;
	SMAANeighborhoodBlendingVS(texcoord, offset);
	float4 color = SMAANeighborhoodBlendingPS(texcoord, offset, RavenTextures[Constants.Color],
		RavenTextures[Constants.Weights]);
	if (Constants.DecodeSrgb != 0)
		color.rgb = RavenDecodeSrgb(color.rgb);
	return float4(color.rgb, 1.0);
}
