// The voxel copy of the scene (docs/GlobalIlluminationDesign.md, T4, G1): RAVEN_VOXEL_LEVELS levels of
// RAVEN_VOXEL_RESOLUTION³ voxels around the camera, the finest RAVEN_VOXEL_SIZE metres and each level twice the one
// before. Every surface that falls in a voxel is written with atomics, so the result does not depend on the order the
// GPU draws them in and a level filled again looks the same: the colour is the running mean of the surfaces, 8 bits a
// channel with their count (at most 255) in the top byte, which is the voxel's coverage; the emitted light is the
// brightest surface's, as RGB9E5. The levels are separate images in separate bindings, so no shader indexes an array
// of images.
#ifndef RAVEN_VOXELS_HLSLI
#define RAVEN_VOXELS_HLSLI

#include "Limits.hlsli"

[[vk::binding(RAVEN_VOXEL_ALBEDO + 0, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo0;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 1, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo1;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 2, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo2;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 3, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo3;
[[vk::binding(RAVEN_VOXEL_EMISSION + 0, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission0;
[[vk::binding(RAVEN_VOXEL_EMISSION + 1, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission1;
[[vk::binding(RAVEN_VOXEL_EMISSION + 2, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission2;
[[vk::binding(RAVEN_VOXEL_EMISSION + 3, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission3;

// Colour in the low three bytes, the count of surfaces in the top one.
uint RavenPackVoxel(float3 color, uint count)
{
	const uint3 bytes = uint3(saturate(color) * 255.0 + 0.5);
	return bytes.r | (bytes.g << 8) | (bytes.b << 16) | (count << 24);
}

// Colour, and coverage in alpha: 1 where any surface was written.
float4 RavenUnpackVoxel(uint packed)
{
	return float4(float3(packed & 0xff, (packed >> 8) & 0xff, (packed >> 16) & 0xff) / 255.0, packed != 0 ? 1.0 : 0.0);
}

// The shared-exponent format of VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: 9 bits of mantissa a channel and 5 of exponent, so
// the largest value is 65408. Zero stays zero, so an empty voxel emits nothing.
uint RavenPackRgb9e5(float3 color)
{
	const float3 clamped = clamp(color, 0.0, 65408.0);
	const float largest = max(max(clamped.r, clamped.g), clamped.b);
	if (largest < 1.0 / 32768.0)
		return 0;
	int exponent = max(-16, int(floor(log2(largest)))) + 16;
	float scale = exp2(float(exponent - 15 - 9));
	if (floor(largest / scale + 0.5) == 512.0)
	{
		scale *= 2.0;
		++exponent;
	}
	const uint3 mantissa = uint3(floor(clamped / scale + 0.5));
	return mantissa.r | (mantissa.g << 9) | (mantissa.b << 18) | (uint(exponent) << 27);
}

float3 RavenUnpackRgb9e5(uint packed)
{
	const float scale = exp2(float(int(packed >> 27) - 15 - 9));
	return float3(packed & 0x1ff, (packed >> 9) & 0x1ff, (packed >> 18) & 0x1ff) * scale;
}

uint RavenLoadVoxelWord(uint level, int3 cell)
{
	switch (level)
	{
	case 0: return RavenVoxelAlbedo0[cell];
	case 1: return RavenVoxelAlbedo1[cell];
	case 2: return RavenVoxelAlbedo2[cell];
	default: return RavenVoxelAlbedo3[cell];
	}
}

// A voxel's colour, and its coverage in alpha.
float4 RavenLoadVoxel(uint level, int3 cell)
{
	return RavenUnpackVoxel(RavenLoadVoxelWord(level, cell));
}

// A voxel's emitted light.
float3 RavenLoadVoxelEmission(uint level, int3 cell)
{
	switch (level)
	{
	case 0: return RavenUnpackRgb9e5(RavenVoxelEmission0[cell]);
	case 1: return RavenUnpackRgb9e5(RavenVoxelEmission1[cell]);
	case 2: return RavenUnpackRgb9e5(RavenVoxelEmission2[cell]);
	default: return RavenUnpackRgb9e5(RavenVoxelEmission3[cell]);
	}
}

// One compare-and-swap of a voxel's colour word; original is what the voxel held.
void RavenSwapVoxel(uint level, int3 cell, uint expected, uint value, out uint original)
{
	switch (level)
	{
	case 0: InterlockedCompareExchange(RavenVoxelAlbedo0[cell], expected, value, original); break;
	case 1: InterlockedCompareExchange(RavenVoxelAlbedo1[cell], expected, value, original); break;
	case 2: InterlockedCompareExchange(RavenVoxelAlbedo2[cell], expected, value, original); break;
	default: InterlockedCompareExchange(RavenVoxelAlbedo3[cell], expected, value, original); break;
	}
}

// Adds a surface to a voxel: its colour into the running mean, its emitted light if brighter. Each try swaps in the
// mean with what the voxel held; a try loses only to another surface's write, and a bounded number keep a crowded
// voxel from stalling the draw.
void RavenStoreVoxel(uint level, int3 cell, float3 color, float3 emission)
{
	uint expected = 0;
	uint value = RavenPackVoxel(color, 1);
	for (uint attempt = 0; attempt < 16; ++attempt)
	{
		uint original;
		RavenSwapVoxel(level, cell, expected, value, original);
		if (original == expected)
			break;
		const uint count = original >> 24;
		if (count >= 255)
			break;
		expected = original;
		const float3 mean = (RavenUnpackVoxel(original).rgb * count + color) / (count + 1);
		value = RavenPackVoxel(mean, count + 1);
	}
	const uint light = RavenPackRgb9e5(emission);
	if (light == 0)
		return;
	switch (level)
	{
	case 0: InterlockedMax(RavenVoxelEmission0[cell], light); break;
	case 1: InterlockedMax(RavenVoxelEmission1[cell], light); break;
	case 2: InterlockedMax(RavenVoxelEmission2[cell], light); break;
	default: InterlockedMax(RavenVoxelEmission3[cell], light); break;
	}
}

// What Voxelize.vert.hlsl writes and Voxelize.frag.hlsl reads: the lit stage's colour, UV, texture and material
// locations, then the position in the level's voxels and the level.
struct RavenVoxelizeVarying
{
	[[vk::location(0)]] float3 Color : COLOR0;
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(6)]] nointerpolation uint Texture : TEXCOORD3;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
	[[vk::location(10)]] float3 Voxel : TEXCOORD7;
	[[vk::location(11)]] nointerpolation uint Level : TEXCOORD8;
};

#endif
