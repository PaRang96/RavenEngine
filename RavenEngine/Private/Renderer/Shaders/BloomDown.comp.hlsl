// Bloom's downsample (docs/VisualQualityDesign.md, V8, T11): one level of the chain, half the size of the image it
// reads, filtered with the 13 bilinear taps of Jimenez's bloom for Call of Duty: Advanced Warfare (SIGGRAPH 2014),
// which keep a moving highlight from shimmering. The first level, read from the full-resolution scene, weighs each of
// its five groups of taps by 1 / (1 + luminance) (Karis), so one very bright pixel cannot flicker as a large glow.
#include "Raven/Common.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(1, 0)]] SamplerState RavenSamplers[2];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

struct BloomConstants
{
	// The image read: its bindless element and the size of one of its texels in UV.
	uint Input;
	// The level written.
	uint Width;
	uint Height;
	// Nonzero for the first level, which weighs its taps by brightness.
	uint First;
	float2 InputTexel;
	float2 Padding;
};
[[vk::push_constant]] BloomConstants Bloom;

// One bilinear tap, offset in the input's texels; a value that is not a finite light counts as none.
float3 Tap(float2 uv, float2 offset)
{
	const float3 value = RavenTextures[Bloom.Input].SampleLevel(RavenSamplers[0], uv + offset * Bloom.InputTexel, 0.0).rgb;
	return all(isfinite(value)) ? max(value, 0.0) : 0.0;
}

float KarisWeight(float3 color)
{
	return 1.0 / (1.0 + RavenLuminance(color));
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= Bloom.Width || id.y >= Bloom.Height)
		return;
	const float2 uv = (float2(id.xy) + 0.5) / float2(Bloom.Width, Bloom.Height);
	const float3 a = Tap(uv, float2(-2.0, -2.0));
	const float3 b = Tap(uv, float2(0.0, -2.0));
	const float3 c = Tap(uv, float2(2.0, -2.0));
	const float3 d = Tap(uv, float2(-2.0, 0.0));
	const float3 e = Tap(uv, float2(0.0, 0.0));
	const float3 f = Tap(uv, float2(2.0, 0.0));
	const float3 g = Tap(uv, float2(-2.0, 2.0));
	const float3 h = Tap(uv, float2(0.0, 2.0));
	const float3 i = Tap(uv, float2(2.0, 2.0));
	const float3 j = Tap(uv, float2(-1.0, -1.0));
	const float3 k = Tap(uv, float2(1.0, -1.0));
	const float3 l = Tap(uv, float2(-1.0, 1.0));
	const float3 m = Tap(uv, float2(1.0, 1.0));
	// Five overlapping boxes of four taps: the inner one carries half the weight, the four outer ones an eighth each.
	const float3 inner = (j + k + l + m) * 0.25;
	const float3 box0 = (a + b + d + e) * 0.25;
	const float3 box1 = (b + c + e + f) * 0.25;
	const float3 box2 = (d + e + g + h) * 0.25;
	const float3 box3 = (e + f + h + i) * 0.25;
	float3 result;
	if (Bloom.First != 0u)
	{
		const float w = KarisWeight(inner) * 0.5;
		const float w0 = KarisWeight(box0) * 0.125;
		const float w1 = KarisWeight(box1) * 0.125;
		const float w2 = KarisWeight(box2) * 0.125;
		const float w3 = KarisWeight(box3) * 0.125;
		result = (inner * w + box0 * w0 + box1 * w1 + box2 * w2 + box3 * w3) / (w + w0 + w1 + w2 + w3);
	}
	else
		result = inner * 0.5 + (box0 + box1 + box2 + box3) * 0.125;
	Output[id.xy] = float4(result, 1.0);
}
