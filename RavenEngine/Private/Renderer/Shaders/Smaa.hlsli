// SMAA, the player's alternative to temporal anti-aliasing (docs/VisualQualityDesign.md, V-C and T18): the
// reference implementation in ThirdParty/smaa, unmodified, with its porting macros mapped onto Raven's
// bindless textures. It runs on the tone-mapped image, gamma-encoded as its luma edge detection expects.
#ifndef RAVEN_SMAA_HLSLI
#define RAVEN_SMAA_HLSLI

#include "Raven/Bindless.hlsli"

struct SmaaConstants
{
	// 1 / width, 1 / height, width, height.
	float4 Metrics;
	// Bindless elements: the tone-mapped image, the edges, the blend weights, and the area and search textures.
	uint Color;
	uint Edges;
	uint Weights;
	uint Area;
	uint Search;
	// Nonzero when the swapchain encodes sRGB itself, so the last pass decodes the gamma-encoded result.
	uint DecodeSrgb;
	// Where the scene area starts in the output, for the last pass; zero for the others.
	int2 Origin;
};
[[vk::push_constant]] SmaaConstants Constants;

// Raven's samplers filter linearly; nearest texels come from loads.
float4 RavenSmaaPoint(Texture2D<float4> image, float2 coord)
{
	uint width;
	uint height;
	image.GetDimensions(width, height);
	const int2 texel = clamp(int2(floor(coord * float2(width, height))), int2(0, 0), int2(width, height) - 1);
	return image.Load(int3(texel, 0));
}

#define SMAA_CUSTOM_SL 1
#define SMAA_PRESET_HIGH
#define SMAA_RT_METRICS Constants.Metrics
#define SMAATexture2D(tex) Texture2D<float4> tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(RavenSamplers[0], coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) RavenSmaaPoint(tex, coord)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(RavenSamplers[0], coord, 0, offset)
#define SMAASample(tex, coord) tex.SampleLevel(RavenSamplers[0], coord, 0)
#define SMAASamplePoint(tex, coord) RavenSmaaPoint(tex, coord)
#define SMAASampleOffset(tex, coord, offset) tex.SampleLevel(RavenSamplers[0], coord, 0, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]

// The vendored file, by its path from this folder (cmake/RavenSmaa.cmake).
#include "../../../../ThirdParty/smaa/SMAA.hlsl"

#endif
