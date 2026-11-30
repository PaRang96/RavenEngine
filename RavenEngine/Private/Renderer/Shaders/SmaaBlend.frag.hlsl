// SMAA's last pass (docs/VisualQualityDesign.md, T18): blends each pixel with its neighbours by the weights
// and writes the display image.
#include "Smaa.hlsli"

float3 DecodeSrgb(float3 value)
{
	const float3 low = value / 12.92;
	const float3 high = pow((value + 0.055) / 1.055, 2.4);
	return select(value <= 0.04045, low, high);
}

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float2 texcoord = position.xy * Constants.Metrics.xy;
	float4 offset;
	SMAANeighborhoodBlendingVS(texcoord, offset);
	float4 color = SMAANeighborhoodBlendingPS(texcoord, offset, RavenTextures[Constants.Color],
		RavenTextures[Constants.Weights]);
	if (Constants.DecodeSrgb != 0)
		color.rgb = DecodeSrgb(color.rgb);
	return float4(color.rgb, 1.0);
}
