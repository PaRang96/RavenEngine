// Resampling filters shared by the passes that read an image between its texels.
#ifndef RAVEN_RESAMPLE_HLSLI
#define RAVEN_RESAMPLE_HLSLI

// The image between texels, with a Catmull-Rom filter from nine bilinear fetches (Jimenez and Sousa), so
// it stays sharp even when it is resampled every frame. The sampler must be bilinear and size is the
// texture's size in texels.
float3 SampleCatmullRom(Texture2D<float4> image, SamplerState bilinear, float2 uv, float2 size)
{
	const float2 position = uv * size;
	const float2 center = floor(position - 0.5) + 0.5;
	const float2 f = position - center;
	const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	const float2 w3 = f * f * (-0.5 + 0.5 * f);
	const float2 w12 = w1 + w2;
	const float2 offset12 = w2 / w12;
	const float2 uv0 = (center - 1.0) / size;
	const float2 uv3 = (center + 2.0) / size;
	const float2 uv12 = (center + offset12) / size;
	float3 result = 0.0;
	result += image.SampleLevel(bilinear, float2(uv0.x, uv0.y), 0).rgb * (w0.x * w0.y);
	result += image.SampleLevel(bilinear, float2(uv12.x, uv0.y), 0).rgb * (w12.x * w0.y);
	result += image.SampleLevel(bilinear, float2(uv3.x, uv0.y), 0).rgb * (w3.x * w0.y);
	result += image.SampleLevel(bilinear, float2(uv0.x, uv12.y), 0).rgb * (w0.x * w12.y);
	result += image.SampleLevel(bilinear, float2(uv12.x, uv12.y), 0).rgb * (w12.x * w12.y);
	result += image.SampleLevel(bilinear, float2(uv3.x, uv12.y), 0).rgb * (w3.x * w12.y);
	result += image.SampleLevel(bilinear, float2(uv0.x, uv3.y), 0).rgb * (w0.x * w3.y);
	result += image.SampleLevel(bilinear, float2(uv12.x, uv3.y), 0).rgb * (w12.x * w3.y);
	result += image.SampleLevel(bilinear, float2(uv3.x, uv3.y), 0).rgb * (w3.x * w3.y);
	return max(result, 0.0);
}

#endif
