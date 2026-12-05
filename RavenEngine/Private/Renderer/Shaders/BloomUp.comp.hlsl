// Bloom's upsample (docs/VisualQualityDesign.md, V8, T11): one level of the chain gains the level below it, enlarged
// with a 3 x 3 tent filter (nine bilinear taps, one texel of the smaller level apart), so the glows of all levels add
// up on the way back to the largest. The level written is read in place: each texel reads only itself.
[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(1, 0)]] SamplerState RavenSamplers[2];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

struct BloomConstants
{
	// The smaller level: its bindless element and the size of one of its texels in UV.
	uint Input;
	// The level written.
	uint Width;
	uint Height;
	uint First;
	float2 InputTexel;
	float2 Padding;
};
[[vk::push_constant]] BloomConstants Bloom;

float3 Tap(float2 uv, float2 offset)
{
	return RavenTextures[Bloom.Input].SampleLevel(RavenSamplers[0], uv + offset * Bloom.InputTexel, 0.0).rgb;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= Bloom.Width || id.y >= Bloom.Height)
		return;
	const float2 uv = (float2(id.xy) + 0.5) / float2(Bloom.Width, Bloom.Height);
	const float3 corners = Tap(uv, float2(-1.0, -1.0)) + Tap(uv, float2(1.0, -1.0)) + Tap(uv, float2(-1.0, 1.0)) +
		Tap(uv, float2(1.0, 1.0));
	const float3 edges = Tap(uv, float2(0.0, -1.0)) + Tap(uv, float2(-1.0, 0.0)) + Tap(uv, float2(1.0, 0.0)) +
		Tap(uv, float2(0.0, 1.0));
	const float3 enlarged = (corners + edges * 2.0 + Tap(uv, float2(0.0, 0.0)) * 4.0) * (1.0 / 16.0);
	Output[id.xy] = float4(Output[id.xy].rgb + enlarged, 1.0);
}
