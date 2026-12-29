#include "Cull.hlsli"

// The camera's late list (docs/CrowdsDesign.md, section 21): after the early list's depth, every object in the frustum
// is tested against the depth pyramid and marked for the next frame's early list, and those that show but were not in
// the early list are added.
[[vk::binding(RAVEN_SCENE_PYRAMID, 0)]] StructuredBuffer<float> Pyramid;
[[vk::binding(RAVEN_SCENE_SEEN, 0)]] RWStructuredBuffer<uint> Seen;

// Pixels a box's screen rectangle is widened by on each side: lines (the wireframe view) light pixels whose centres are
// up to half a pixel from them, and the rasterizer snaps vertices to a sixteenth of a pixel or finer.
static const float OcclusionMargin = 1.0;

// Whether the depth pyramid hides a world box (section 21): its eight corners go through the matrix the depth was drawn
// with, and it is hidden only where its nearest corner lies behind the farthest depth of every pyramid texel its screen
// rectangle touches, at the level where that is three by three texels at most. Reverse-Z: nearer is larger. A box that
// reaches the camera's plane, or covers more than the coarsest level can test, is kept.
bool Occluded(float3 center, float3 extent)
{
	float4 rows[4];
	[unroll]
	for (uint row = 0; row < 4; ++row)
		rows[row] = asfloat(Upload.Load4(Cull.OcclusionOffset + row * 16u));
	float2 lowest = 1.0e30;
	float2 highest = -1.0e30;
	float nearest = 0.0;
	[unroll]
	for (uint corner = 0; corner < 8; ++corner)
	{
		const float3 side = float3((corner & 1u) != 0 ? 1.0 : -1.0, (corner & 2u) != 0 ? 1.0 : -1.0,
			(corner & 4u) != 0 ? 1.0 : -1.0);
		const float4 position = float4(center + extent * side, 1.0);
		const float4 clip = float4(dot(rows[0], position), dot(rows[1], position), dot(rows[2], position), dot(rows[3], position));
		if (!(clip.w > 1.0e-6))
			return false;
		const float3 device = clip.xyz / clip.w;
		lowest = min(lowest, device.xy);
		highest = max(highest, device.xy);
		nearest = max(nearest, device.z);
	}
	// The depth image's pixels the box can light, the rectangle widened by OcclusionMargin, then the first level's texels,
	// each of which covers two by two pixels. The viewport maps x and y from -1 to 1 onto the pixels from the top left.
	const uint2 depthSize = uint2(Cull.DepthWidth, Cull.DepthHeight);
	const float2 size = float2(depthSize);
	const float2 low = clamp(floor((lowest * 0.5 + 0.5) * size - OcclusionMargin), 0.0, size - 1.0);
	const float2 high = clamp(floor((highest * 0.5 + 0.5) * size + OcclusionMargin), 0.0, size - 1.0);
	const uint2 first = uint2(low) >> 1u;
	const uint2 last = uint2(high) >> 1u;
	// The finest level where the rectangle spans at most three texels on each side.
	const uint span = max(last.x - first.x, last.y - first.y) + 1u;
	const uint level = span <= 2u ? 0u : firstbithigh(span - 1u);
	if (level >= RAVEN_PYRAMID_LEVELS)
		return false;
	const uint2 from = first >> level;
	const uint2 to = last >> level;
	const uint width = RavenPyramidSize(depthSize, level).x;
	const uint offset = RavenPyramidOffset(depthSize, level);
	float farthest = 1.0;
	for (uint y = from.y; y <= to.y; ++y)
		for (uint x = from.x; x <= to.x; ++x)
			farthest = min(farthest, Pyramid[offset + y * width + x]);
	return nearest < farthest;
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint slot = id.x;
	if (slot >= Cull.ObjectCount)
		return;
	RavenCullBox box;
	// The early list drew what it marked, with the same tests, so the late list adds only the rest that shows.
	const bool inside = RavenCullInView(slot, box);
	const bool drawn = inside && Seen[slot] != 0u;
	const bool shows = inside && !Occluded(box.Center, box.Extent);
	Seen[slot] = shows ? 1u : 0u;
	if (shows && !drawn)
		RavenCullAppend(slot, box);
}
