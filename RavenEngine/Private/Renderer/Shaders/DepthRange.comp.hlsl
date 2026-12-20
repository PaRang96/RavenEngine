// The nearest and farthest depth the camera drew (docs/VisualQualityDesign.md, T8). Each group reduces a
// 32 x 32 tile of the reverse-Z depth image, then merges its result into the slot's words: word 0 the
// smallest drawn depth (the farthest), word 1 the largest (the nearest); and the group whose tile holds the
// image's centre writes its own nearest to word 2, where GI's copies of the scene look (GlobalIlluminationDesign.md,
// G5b). Zero, the cleared far plane, is
// sky and not counted. Positive floats order like their bits, so the words compare as integers. Within a
// group the threads halve their results step by step rather than all updating one shared word, which
// would make them wait on each other.

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] RWStructuredBuffer<uint> Result;

struct DepthRangeConstants
{
	uint Element;
	uint Width;
	uint Height;
	uint Padding;
};

[[vk::push_constant]] DepthRangeConstants Range;

groupshared uint GroupFarthest[256];
groupshared uint GroupNearest[256];

[numthreads(16, 16, 1)]
void CSMain(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex)
{
	uint farthest = 0xFFFFFFFFu;
	uint nearest = 0u;
	const uint2 base = id.xy * 2u;
	[unroll]
	for (uint y = 0; y < 2; ++y)
	{
		[unroll]
		for (uint x = 0; x < 2; ++x)
		{
			const uint2 texel = base + uint2(x, y);
			if (texel.x < Range.Width && texel.y < Range.Height)
			{
				const float depth = RavenTextures[Range.Element].Load(int3(texel, 0)).r;
				if (depth > 0.0)
				{
					farthest = min(farthest, asuint(depth));
					nearest = max(nearest, asuint(depth));
				}
			}
		}
	}
	GroupFarthest[index] = farthest;
	GroupNearest[index] = nearest;
	GroupMemoryBarrierWithGroupSync();
	[unroll]
	for (uint stride = 128u; stride > 0u; stride >>= 1u)
	{
		if (index < stride)
		{
			GroupFarthest[index] = min(GroupFarthest[index], GroupFarthest[index + stride]);
			GroupNearest[index] = max(GroupNearest[index], GroupNearest[index + stride]);
		}
		GroupMemoryBarrierWithGroupSync();
	}
	if (index == 0 && GroupNearest[0] != 0u)
	{
		InterlockedMin(Result[0], GroupFarthest[0]);
		InterlockedMax(Result[1], GroupNearest[0]);
	}
	if (index == 0 && all(group.xy == uint2(Range.Width, Range.Height) / 2u / 32u))
		Result[2] = GroupNearest[0];
}
