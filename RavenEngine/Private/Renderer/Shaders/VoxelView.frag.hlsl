// The voxel view (F7; docs/GlobalIlluminationDesign.md, T8, G1): each pixel's ray walks the voxel copy, finest level
// first and on through each coarser one where the finer ends, and shows the first voxel it meets: its colour, shaded by
// the face it was entered through so the voxels read as blocks, plus its emitted light. The output pass shows values as
// display values (RAVEN_SHOW_VALUES), so the linear colour is encoded first and reads as the surface's texture does. It
// writes the voxel's depth, so temporal anti-aliasing follows the camera over it, and leaves the motion to the camera.
#include "Raven/Common.hlsli"
#include "Raven/Frame.hlsli"
#include "Raven/Voxels.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

// VulkanVoxels::ViewConstants.
struct VoxelViewConstants
{
	// From clip space to world space: the inverse of the frame's view-projection, jitter included.
	float4 ClipToWorld[4];
	// Each level's lowest corner and its voxel size in W; W is 0 for a level not filled yet.
	float4 Placements[RAVEN_VOXEL_LEVELS];
};
[[vk::push_constant]] VoxelViewConstants Constants;

struct VoxelViewOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
	float Depth : SV_Depth;
};

float3 Unproject(float2 clip, float depth)
{
	const float4 world = Constants.ClipToWorld[0] * clip.x + Constants.ClipToWorld[1] * clip.y +
		Constants.ClipToWorld[2] * depth + Constants.ClipToWorld[3];
	return world.xyz / world.w;
}

// Where a ray enters and leaves a box, as distances along it; the entry axis is the one whose slab it crosses last.
float2 Slabs(float3 origin, float3 inverse, float3 low, float3 high, out uint axis)
{
	const float3 a = (low - origin) * inverse;
	const float3 b = (high - origin) * inverse;
	const float3 near = min(a, b);
	const float3 far = max(a, b);
	axis = near.x > near.y ? (near.x > near.z ? 0u : 2u) : (near.y > near.z ? 1u : 2u);
	return float2(max(max(near.x, near.y), near.z), min(min(far.x, far.y), far.z));
}

VoxelViewOutput PSMain(float4 position : SV_Position)
{
	const float2 clip = position.xy * RavenFrameData.Jitter.zw * 2.0 - 1.0;
	// Reverse-Z (docs/VisualQualityDesign.md, T5): 1 is the near plane. Two points give the ray for any projection.
	const float3 origin = Unproject(clip, 1.0);
	const float3 direction = normalize(Unproject(clip, 0.5) - origin);
	// Axes the ray does not move along never reach their next boundary.
	float3 inverse;
	[unroll] for (uint component = 0; component < 3; ++component)
		inverse[component] = 1.0 / (abs(direction[component]) > 1.0e-6 ? direction[component] : 1.0e-6);
	const int3 step = int3(direction.x < 0.0 ? -1 : 1, direction.y < 0.0 ? -1 : 1, direction.z < 0.0 ? -1 : 1);

	VoxelViewOutput output;
	output.Color = float4(0.02, 0.02, 0.03, 1.0);
	output.Motion = float2(65504.0, 65504.0);
	output.Depth = 0.0;
	float travelled = 0.0;
	for (uint level = 0; level < RAVEN_VOXEL_LEVELS; ++level)
	{
		const float size = Constants.Placements[level].w;
		if (size <= 0.0)
			continue;
		const float3 corner = Constants.Placements[level].xyz;
		uint axis;
		const float2 span = Slabs(origin, inverse, corner, corner + size * RAVEN_VOXEL_RESOLUTION, axis);
		float t = max(span.x, travelled);
		if (t >= span.y)
			continue;
		// A ray that starts inside the level enters through no face of it.
		if (t > span.x)
			axis = 3u;
		const float3 start = (origin + direction * t - corner) / size;
		int3 cell = clamp(int3(floor(start)), 0, RAVEN_VOXEL_RESOLUTION - 1);
		const float3 delta = abs(inverse) * size;
		float3 next = t + ((float3(cell) + float3(step > 0) - start) * size) * inverse;
		for (uint walk = 0; walk < 3 * RAVEN_VOXEL_RESOLUTION; ++walk)
		{
			const float4 voxel = RavenLoadVoxel(level, cell);
			if (voxel.a > 0.0)
			{
				// Lit from above: tops brightest, then the x faces, then the z faces, then undersides.
				const float shade = axis == 1u ? (step.y < 0 ? 1.0 : 0.45) : axis == 0u ? 0.8 : axis == 2u ? 0.65 : 1.0;
				const float3 emitted = min(RavenLoadVoxelEmission(level, cell) * RavenFrameData.Exposure.x, 1.0);
				output.Color = float4(RavenEncodeSrgb(saturate(voxel.rgb * shade + emitted)), 1.0);
				const float3 hit = origin + direction * t;
				const float4 projected = RavenFrameData.ViewProjection[0] * hit.x + RavenFrameData.ViewProjection[1] * hit.y +
					RavenFrameData.ViewProjection[2] * hit.z + RavenFrameData.ViewProjection[3];
				output.Depth = saturate(projected.z / projected.w);
				return output;
			}
			axis = next.x < next.y ? (next.x < next.z ? 0u : 2u) : (next.y < next.z ? 1u : 2u);
			t = next[axis];
			if (t >= span.y)
				break;
			cell[axis] += step[axis];
			next[axis] += delta[axis];
		}
		travelled = span.y;
	}
	return output;
}
