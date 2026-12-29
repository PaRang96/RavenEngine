#include "GpuScene.hlsli"

// The depth pyramid occlusion culling tests against (docs/CrowdsDesign.md, section 21), from the depth the camera's early
// list drew. Each texel keeps the farthest depth under it: reverse-Z, so the smallest value. One dispatch writes five
// levels: each thread reduces two by two texels of the level before (or of the depth image) into one of FirstLevel, and
// the group halves its 16 x 16 results four more times. Texels past an image's edge count as the near plane, which
// lowers no minimum.
[[vk::binding(RAVEN_SCENE_PYRAMID, 0)]] RWStructuredBuffer<float> Pyramid;
[[vk::binding(0, 1)]] Texture2D<float4> RavenTextures[];

struct PyramidConstants
{
	// The depth image's bindless element and size.
	uint Depth;
	uint Width;
	uint Height;
	// 0 reads the depth image; a later level reads the level before it.
	uint FirstLevel;
	// Taken off every depth: one step of a 16-bit depth image, whose rounding may bring a surface nearer than it is;
	// 0 for a float one.
	float Slack;
};

[[vk::push_constant]] PyramidConstants Build;

groupshared float Tile[RAVEN_PYRAMID_GROUP][RAVEN_PYRAMID_GROUP];

// The farthest of the two by two texels under texel of FirstLevel.
float ReadSource(uint2 texel)
{
	const uint2 depthSize = uint2(Build.Width, Build.Height);
	float farthest = 1.0;
	[unroll]
	for (uint y = 0; y < 2; ++y)
	{
		[unroll]
		for (uint x = 0; x < 2; ++x)
		{
			const uint2 source = texel * 2u + uint2(x, y);
			if (Build.FirstLevel == 0)
			{
				if (all(source < depthSize))
					farthest = min(farthest, max(RavenTextures[Build.Depth].Load(int3(source, 0)).r - Build.Slack, 0.0));
			}
			else
			{
				const uint level = Build.FirstLevel - 1u;
				const uint2 size = RavenPyramidSize(depthSize, level);
				if (all(source < size))
					farthest = min(farthest, Pyramid[RavenPyramidOffset(depthSize, level) + source.y * size.x + source.x]);
			}
		}
	}
	return farthest;
}

void Store(uint level, uint2 texel, float farthest)
{
	const uint2 depthSize = uint2(Build.Width, Build.Height);
	const uint2 size = RavenPyramidSize(depthSize, level);
	if (all(texel < size))
		Pyramid[RavenPyramidOffset(depthSize, level) + texel.y * size.x + texel.x] = farthest;
}

[numthreads(RAVEN_PYRAMID_GROUP, RAVEN_PYRAMID_GROUP, 1)]
void CSMain(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
	float farthest = ReadSource(id.xy);
	Store(Build.FirstLevel, id.xy, farthest);
	Tile[local.y][local.x] = farthest;
	[unroll]
	for (uint step = 1; step < RAVEN_PYRAMID_LEVELS_PER_DISPATCH; ++step)
	{
		const uint span = uint(RAVEN_PYRAMID_GROUP) >> step;
		const bool reduces = all(local.xy < span);
		GroupMemoryBarrierWithGroupSync();
		if (reduces)
		{
			const uint2 child = local.xy * 2u;
			farthest = min(min(Tile[child.y][child.x], Tile[child.y][child.x + 1]),
				min(Tile[child.y + 1][child.x], Tile[child.y + 1][child.x + 1]));
		}
		GroupMemoryBarrierWithGroupSync();
		if (reduces)
		{
			Tile[local.y][local.x] = farthest;
			Store(Build.FirstLevel + step, group.xy * span + local.xy, farthest);
		}
	}
}
