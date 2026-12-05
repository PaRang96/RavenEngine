// The local lights' clusters (docs/VisualQualityDesign.md, V6): one thread per cell of the grid of screen tiles and
// depth slices, listing the lights whose range reaches the cell's box in view space, then the decals (V8) whose boxes'
// spheres reach it, in buffer order, which is their sort order. Depth slices grow geometrically from the near to the
// far depth, so cells stay about as deep as they are wide.
#include "Raven/Frame.hlsli"

[[vk::binding(0, 0)]] ConstantBuffer<RavenFrameRecord> Frame;
[[vk::binding(1, 0)]] StructuredBuffer<RavenLightData> Lights;
// Per cluster its first light index and count, then its first decal index and count; the element after the last
// cluster counts the indices written.
[[vk::binding(2, 0)]] RWStructuredBuffer<uint4> Ranges;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> Indices;
[[vk::binding(5, 0)]] StructuredBuffer<RavenDecalData> Decals;

static const uint ClusterCount = RAVEN_CLUSTER_TILES_X * RAVEN_CLUSTER_TILES_Y * RAVEN_CLUSTER_SLICES;

// A point of the view at normalized device x, y and view depth (metres in front of the camera).
float3 ViewPoint(float2 ndc, float depth)
{
	const bool perspective = asuint(Frame.LocalLights.y) != 0u;
	const float scale = perspective ? depth : 1.0;
	return float3(ndc.x * scale / Frame.ClusterProjection.x, ndc.y * scale / Frame.ClusterProjection.y, -depth);
}

// Whether a world-space sphere, center and radius, reaches the view-space box.
bool Reaches(float4 sphere, float3 boxMin, float3 boxMax)
{
	const float4 world = float4(sphere.xyz, 1.0);
	const float3 center = float3(dot(float4(Frame.View[0].x, Frame.View[1].x, Frame.View[2].x, Frame.View[3].x), world),
		dot(float4(Frame.View[0].y, Frame.View[1].y, Frame.View[2].y, Frame.View[3].y), world),
		dot(float4(Frame.View[0].z, Frame.View[1].z, Frame.View[2].z, Frame.View[3].z), world));
	const float3 nearest = clamp(center, boxMin, boxMax);
	const float3 offset = center - nearest;
	return dot(offset, offset) <= sphere.w * sphere.w;
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint cluster = id.x;
	if (cluster >= ClusterCount)
		return;
	const uint tileX = cluster % RAVEN_CLUSTER_TILES_X;
	const uint tileY = (cluster / RAVEN_CLUSTER_TILES_X) % RAVEN_CLUSTER_TILES_Y;
	const uint slice = cluster / (RAVEN_CLUSTER_TILES_X * RAVEN_CLUSTER_TILES_Y);

	// The cell's box: its tile's corners at the slice's two depths.
	const float2 size = 1.0 / Frame.Jitter.zw;
	const float2 tile = Frame.Clusters.zw;
	const float2 low = float2(tileX, tileY) * tile / size * 2.0 - 1.0;
	const float2 high = min(float2(tileX + 1, tileY + 1) * tile / size, 1.0) * 2.0 - 1.0;
	const float nearDepth = exp2((slice - Frame.Clusters.y) / Frame.Clusters.x);
	const float farDepth = exp2((slice + 1 - Frame.Clusters.y) / Frame.Clusters.x);
	float3 boxMin = 1.0e30;
	float3 boxMax = -1.0e30;
	[unroll]
	for (uint corner = 0; corner < 8; ++corner)
	{
		const float2 ndc = float2((corner & 1u) != 0u ? high.x : low.x, (corner & 2u) != 0u ? high.y : low.y);
		const float3 p = ViewPoint(ndc, (corner & 4u) != 0u ? farDepth : nearDepth);
		boxMin = min(boxMin, p);
		boxMax = max(boxMax, p);
	}

	uint found[RAVEN_CLUSTER_MAX_LIGHTS];
	uint count = 0;
	const uint lights = asuint(Frame.LocalLights.x);
	for (uint index = 0; index < lights && count < RAVEN_CLUSTER_MAX_LIGHTS; ++index)
		if (Reaches(Lights[index].PositionRange, boxMin, boxMax))
			found[count++] = index;
	uint first = 0;
	if (count != 0)
		InterlockedAdd(Ranges[ClusterCount].x, count, first);
	for (uint i = 0; i < count; ++i)
		Indices[first + i] = found[i];

	// The decals, into the same list after the lights; found is free again.
	uint decalCount = 0;
	const uint decals = asuint(Frame.LocalLights.z);
	for (uint index = 0; index < decals && decalCount < RAVEN_CLUSTER_MAX_DECALS; ++index)
		if (Reaches(Decals[index].Bounds, boxMin, boxMax))
			found[decalCount++] = index;
	uint decalFirst = 0;
	if (decalCount != 0)
		InterlockedAdd(Ranges[ClusterCount].x, decalCount, decalFirst);
	for (uint i = 0; i < decalCount; ++i)
		Indices[decalFirst + i] = found[i];
	Ranges[cluster] = uint4(first, count, decalFirst, decalCount);
}
