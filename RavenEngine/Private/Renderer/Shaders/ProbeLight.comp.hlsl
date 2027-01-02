// The probes' light on the camera's surfaces (docs/GlobalIlluminationDesign.md, T6, G3), at ambient occlusion's reduced
// resolution (ReducedSurface.hlsli): per pixel inside the scene pass it cost the M1 Pro 6 ms at 1440p, and the probes
// are read for only a quarter of these texels (CSMain). The normal lacks the normal map, which diffuse light this smooth
// barely shows. In rgb, the diffuse light the surface receives: the probes' where they hold light, the sky's along the
// normal where they do not. In alpha, how much of the sky's reflections reach it.
//
// With the screen-probe gather (GI-G step 6, ScreenProbes.hlsli), the light is the filtered screen probes' where they
// share the texel's surface, the grids' where none does, and each texel keeps most of the light it had the previous
// frame where that frame showed the same surface there: the probes are placed and their rays turned anew each frame, so
// the history averages them.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
[[vk::binding(0, 2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

#include "Raven/Equirect.hlsli"
#include "Raven/Probes.hlsli"
#include "ReducedSurface.hlsli"
#include "ScreenProbes.hlsli"

// The share of the light this frame's probes give a texel that keeps its history; the rest is the history's.
static const float NewShare = 0.15;
// How far in metres the surface the previous frame's texel was lit for may lie from this texel's, along the view, for
// the texel to keep its light: a tenth of a metre, and a hundredth of the distance more, where the depth is coarser. A
// share of the distance alone (5%) let a unit half a metre in front of the ground keep the ground's light as it walked
// by, and showed as a fading copy of where it had been.
static const float HistoryReach = 0.1;
static const float HistoryReachPerMetre = 0.01;
// The screen probes' weight (GatheredLight) from which they alone light a texel; below it the grids' light makes up
// the rest.
static const float Covered = 0.25;

// The probe grids' light at a surface.
float4 GridLight(ReducedSurface surface)
{
	return RavenProbeOrSkyIrradiance(surface.Position, surface.Normal, surface.ToViewer);
}

// The light at one texel, and its distance from the camera (negative for the sky, which nothing lights).
float4 LightAt(int2 texel, int block, out float distance)
{
	const ReducedSurface surface = ReducedSurfaceAt(texel, block);
	distance = surface.Distance;
	if (!surface.Found)
		return float4(0.0, 0.0, 0.0, 1.0);
	if (Constants.Probes == 0u)
		return GridLight(surface);
	float covered;
	const float4 gathered = GatheredLight(surface, texel * block, covered);
	return covered >= Covered ? gathered : lerp(GridLight(surface), gathered, covered / Covered);
}

// The light a texel keeps: this frame's, blended with the previous frame's texel at the same place where the surface
// that texel was lit for lies within HistoryReach of this texel's. Each texel stands for the top-left pixel of its
// block (ReducedSurface.hlsli), so that pixel's previous depth is the one tested.
float4 Kept(int2 texel, int block, float4 light)
{
	if (Constants.History == 0u)
		return light;
	const int2 pixel = texel * block;
	const float depth = DepthAt(pixel);
	if (depth == 0.0)
		return light;
	const float3 position = WorldAt(pixel, depth);
	const float4 previous = PreviousClipOf(position);
	if (previous.w <= 0.0 || any(abs(previous.xy) >= previous.w))
		return light;
	uint2 texels;
	Output.GetDimensions(texels.x, texels.y);
	const int2 had = clamp(int2((previous.xy / previous.w * 0.5 + 0.5) * float2(texels)), 0, int2(texels) - 1);
	const int2 size = int2(Constants.Width, Constants.Height);
	const float hadDepth = RavenTextures[Constants.PreviousDepth].Load(int3(min(had * block, size - 1), 0)).r;
	if (hadDepth == 0.0)
		return light;
	// Both distances along the previous view, in metres, through this frame's lens, which a zoom moves only a little
	// from one frame to the next.
	const float expected = RavenDepthToMetres(RavenFrameData, previous.z / previous.w);
	if (abs(RavenDepthToMetres(RavenFrameData, hadDepth) - expected) > HistoryReach + HistoryReachPerMetre * expected)
		return light;
	return lerp(RavenTextures[Constants.History].Load(int3(had, 0)), light, NewShare);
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
			Output[texel] = Kept(texel, block, SparseLight[index]);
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
		Output[texel] = Kept(texel, block, weights > 1.0e-3 ? sum / weights : LightAt(texel, block, unused));
	}
}
