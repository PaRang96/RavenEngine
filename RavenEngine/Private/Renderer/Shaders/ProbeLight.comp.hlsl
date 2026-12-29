// The probes' light on the camera's surfaces (docs/GlobalIlluminationDesign.md, T6, G3), at ambient occlusion's reduced
// resolution (ReducedSurface.hlsli): per pixel inside the scene pass it cost the M1 Pro 6 ms at 1440p, and the probes
// are read for only a quarter of these texels (CSMain). The normal lacks the normal map, which diffuse light this smooth
// barely shows. In rgb, the diffuse light the surface receives: the probes' where they hold light, the sky's along the
// normal where they do not. In alpha, how much of the sky's reflections reach it.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
[[vk::binding(0, 2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

#include "Raven/Equirect.hlsli"
#include "Raven/Probes.hlsli"
#include "ReducedSurface.hlsli"

// The light at one texel, and its distance from the camera (negative for the sky, which nothing lights).
float4 LightAt(int2 texel, int block, out float distance)
{
	const ReducedSurface surface = ReducedSurfaceAt(texel, block);
	distance = surface.Distance;
	if (!surface.Found)
		return float4(0.0, 0.0, 0.0, 1.0);
	const RavenProbeLight probes = RavenProbeIrradiance(surface.Position, surface.Normal, surface.ToViewer);
	const uint diffuseMap = asuint(RavenFrameData.Environment.y);
	const float3 sky = asuint(RavenFrameData.Environment.x) != 0u ? RavenSampleEquirect(diffuseMap, surface.Normal, 0.0) :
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
	const int block = ReducedBlock(size.x);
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
		const float3 position = WorldAt(pixel, depth);
		const float distance = length(position - RavenSeenFrom(RavenFrameData, position));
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
