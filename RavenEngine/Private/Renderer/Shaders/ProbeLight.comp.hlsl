// The probes' light on the camera's surfaces (docs/GlobalIlluminationDesign.md, T6, G3), at ambient occlusion's reduced
// resolution: per pixel inside the scene pass it cost the M1 Pro 6 ms at 1440p, and the probes are read for only a
// quarter of these texels (CSMain). Each texel stands for the top-left pixel
// of its block, as ambient occlusion's do, so the scene pass weighs both by the same depths when it upsamples them
// (RavenReducedLighting). From the depth prepass it rebuilds the surface and its normal, without the normal map, which
// diffuse light this smooth barely shows, and writes in rgb the diffuse light the surface receives: the probes' where
// they hold light, the sky's along the normal where they do not. In alpha, how much of the sky's reflections reach it.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
[[vk::binding(0, 2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

#include "Raven/Equirect.hlsli"
#include "Raven/Probes.hlsli"

// VulkanProbes::LightConstants.
struct ProbeLightConstants
{
	// From clip space to world space, the inverse of the frame's view-projection, jitter included.
	float4 ClipToWorld[4];
	// The scene depth's bindless element and its size.
	uint Depth;
	uint Width;
	uint Height;
	uint Padding;
};
[[vk::push_constant]] ProbeLightConstants Constants;

// The depth at a full-resolution pixel, 0 (the far plane, reverse-Z) outside the image.
float DepthAt(int2 pixel)
{
	if (any(pixel < 0) || pixel.x >= int(Constants.Width) || pixel.y >= int(Constants.Height))
		return 0.0;
	return RavenTextures[Constants.Depth].Load(int3(pixel, 0)).r;
}

float3 WorldAt(int2 pixel, float depth)
{
	const float2 clip = (float2(pixel) + 0.5) / float2(Constants.Width, Constants.Height) * 2.0 - 1.0;
	const float4 world = Constants.ClipToWorld[0] * clip.x + Constants.ClipToWorld[1] * clip.y +
		Constants.ClipToWorld[2] * depth + Constants.ClipToWorld[3];
	return world.xyz / world.w;
}

// The step to the neighbour on one axis whose depth continues the surface best: the nearer in depth of the two, so
// an edge does not bend the normal. Zero where neither side has a surface.
float3 SurfaceStep(int2 pixel, int2 offset, float depth, float3 position)
{
	const float before = DepthAt(pixel - offset);
	const float after = DepthAt(pixel + offset);
	const bool useAfter = after != 0.0 && (before == 0.0 || abs(after - depth) <= abs(before - depth));
	if (useAfter)
		return WorldAt(pixel + offset, after) - position;
	if (before != 0.0)
		return position - WorldAt(pixel - offset, before);
	return float3(0.0, 0.0, 0.0);
}

// The light at one texel, and its distance from the camera (negative for the sky, which nothing lights).
float4 LightAt(int2 texel, int block, out float distance)
{
	const int2 pixel = texel * block;
	const float depth = DepthAt(pixel);
	if (depth == 0.0)
	{
		distance = -1.0;
		return float4(0.0, 0.0, 0.0, 1.0);
	}
	const float3 position = WorldAt(pixel, depth);
	const float3 fromViewer = position - RavenFrameData.CameraPosition.xyz;
	distance = length(fromViewer);
	const float3 toViewer = -fromViewer / max(distance, 1.0e-6);
	const float3 across = SurfaceStep(pixel, int2(block, 0), depth, position);
	const float3 down = SurfaceStep(pixel, int2(0, block), depth, position);
	float3 normal = cross(across, down);
	const float length2 = dot(normal, normal);
	normal = length2 > 1.0e-20 ? normal * rsqrt(length2) : toViewer;
	if (dot(normal, toViewer) < 0.0)
		normal = -normal;

	const RavenProbeLight probes = RavenProbeIrradiance(position, normal, toViewer);
	const uint diffuseMap = asuint(RavenFrameData.Environment.y);
	const float3 sky = asuint(RavenFrameData.Environment.x) != 0u ? RavenSampleEquirect(diffuseMap, normal, 0.0) :
		RavenFrameData.SkyLuminance.rgb;
	return float4(lerp(sky, probes.Irradiance, probes.Covered), lerp(1.0, probes.Sky, probes.Covered));
}

// Each group reads the probes at 8 x 8 texels, every second one along each axis, and writes the 14 x 14 texels between
// them; the groups overlap by one read, so every thread reads the probes once.
static const uint Reads = 8;
static const uint Written = 2 * (Reads - 1);
groupshared float4 SparseLight[Reads * Reads];
groupshared float SparseDistance[Reads * Reads];

// The probes are read at a quarter of the texels; the rest weigh their read neighbours by how near each is in depth,
// as the scene pass upsamples, and read the probes themselves only where none continues their surface.
[numthreads(Reads, Reads, 1)]
void CSMain(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	uint2 size;
	Output.GetDimensions(size.x, size.y);
	const int block = int((Constants.Width + size.x - 1u) / size.x);
	const int2 corner = int2(group.xy * Written);
	{
		const int2 texel = min(corner + 2 * int2(local.xy), int2(size) - 1);
		float distance;
		SparseLight[index] = LightAt(texel, block, distance);
		SparseDistance[index] = distance;
	}
	GroupMemoryBarrierWithGroupSync();
	if (local.x >= Reads - 1 || local.y >= Reads - 1)
		return;
	// This thread's 2 x 2 texels, between its read and the next ones.
	for (uint quad = 0; quad < 4; ++quad)
	{
		const uint2 step = uint2(quad & 1u, quad >> 1u);
		const int2 texel = corner + 2 * int2(local.xy) + int2(step);
		if (texel.x >= int(size.x) || texel.y >= int(size.y))
			continue;
		if (quad == 0u)
		{
			// The read texel itself.
			Output[texel] = SparseLight[index];
			continue;
		}
		const int2 pixel = texel * block;
		const float depth = DepthAt(pixel);
		if (depth == 0.0)
		{
			Output[texel] = float4(0.0, 0.0, 0.0, 1.0);
			continue;
		}
		const float distance = length(WorldAt(pixel, depth) - RavenFrameData.CameraPosition.xyz);
		const float2 between = float2(step) * 0.5;
		float4 sum = 0.0;
		float weights = 0.0;
		[unroll]
		for (uint neighbour = 0; neighbour < 4; ++neighbour)
		{
			const uint2 offset = uint2(neighbour & 1u, neighbour >> 1u);
			const uint sparse = (local.y + offset.y) * Reads + local.x + offset.x;
			const float2 bilinear = lerp(1.0 - between, between, float2(offset));
			const float other = SparseDistance[sparse];
			const float weight = other < 0.0 ? 0.0 :
				bilinear.x * bilinear.y * exp(-abs(other - distance) / (0.05 * distance));
			sum += SparseLight[sparse] * weight;
			weights += weight;
		}
		float unused;
		Output[texel] = weights > 1.0e-3 ? sum / weights : LightAt(texel, block, unused);
	}
}
