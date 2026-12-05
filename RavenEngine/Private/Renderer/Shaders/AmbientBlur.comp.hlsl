// Ambient occlusion's blur (docs/VisualQualityDesign.md, V7, T10): a 5 x 5 average of the traced reduced-resolution
// visibility, weighted by how close each texel's view depth is to the centre's, so occlusion does not bleed across
// edges between near and far surfaces. It keeps the depth beside the result for the shading's upsampling.
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

struct BlurConstants
{
	uint Input;
	uint Width;
	uint Height;
	uint Padding;
};
[[vk::push_constant]] BlurConstants Blur;

// Texels on each side of the centre.
static const int Reach = 2;
// The relative depth difference at which a neighbour's weight has fallen to about a third.
static const float DepthTolerance = 0.05;

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= Blur.Width || id.y >= Blur.Height)
		return;
	const float4 centre = RavenTextures[Blur.Input].Load(int3(id.xy, 0));
	float sum = 0.0;
	float weights = 0.0;
	[unroll]
	for (int y = -Reach; y <= Reach; ++y)
	{
		[unroll]
		for (int x = -Reach; x <= Reach; ++x)
		{
			const int2 texel = clamp(int2(id.xy) + int2(x, y), int2(0, 0), int2(Blur.Width - 1, Blur.Height - 1));
			const float4 value = RavenTextures[Blur.Input].Load(int3(texel, 0));
			const float weight = exp(-abs(value.y - centre.y) / (DepthTolerance * centre.y));
			sum += value.x * weight;
			weights += weight;
		}
	}
	Output[id.xy] = float4(sum / max(weights, 1.0e-6), centre.y, 0.0, 0.0);
}
