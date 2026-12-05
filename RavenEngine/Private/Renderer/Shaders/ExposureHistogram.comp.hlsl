// Automatic exposure's measurement (docs/VisualQualityDesign.md, V5): a histogram of the scene's luminance in
// cd/m², RAVEN_EXPOSURE_BINS bins of log2 luminance from 2^-10 to 2^20, from one pixel in each block of
// RAVEN_EXPOSURE_SAMPLE_STRIDE texels across. The scene holds
// exposed values, so each is divided by the exposure the frame used.
#include "Raven/Common.hlsli"
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] RWStructuredBuffer<uint> Bins;

struct ExposureConstants
{
	uint Element;
	uint Width;
	uint Height;
	// One over the exposure the frame was drawn with.
	float InverseExposure;
};

[[vk::push_constant]] ExposureConstants Exposure;

static const uint BinCount = RAVEN_EXPOSURE_BINS;
static const float MinLog = RAVEN_EXPOSURE_MIN_LOG;
static const float LogRange = RAVEN_EXPOSURE_LOG_RANGE;

groupshared uint GroupBins[BinCount];

[numthreads(16, 16, 1)]
void CSMain(uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
	if (index < BinCount)
		GroupBins[index] = 0u;
	GroupMemoryBarrierWithGroupSync();
	const uint2 texel = id.xy * RAVEN_EXPOSURE_SAMPLE_STRIDE + 1u;
	if (texel.x < Exposure.Width && texel.y < Exposure.Height)
	{
		const float3 color = RavenTextures[Exposure.Element].Load(int3(texel, 0)).rgb;
		const float luminance = RavenLuminance(color) * Exposure.InverseExposure;
		if (luminance > 0.0 && !isinf(luminance) && !isnan(luminance))
		{
			const float position = saturate((log2(luminance) - MinLog) / LogRange);
			InterlockedAdd(GroupBins[min(uint(position * BinCount), BinCount - 1u)], 1u);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (index < BinCount && GroupBins[index] != 0u)
		InterlockedAdd(Bins[index], GroupBins[index]);
}
