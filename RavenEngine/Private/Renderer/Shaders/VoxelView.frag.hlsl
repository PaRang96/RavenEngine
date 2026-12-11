// The voxel view (F7; docs/GlobalIlluminationDesign.md, T8, G1): each pixel's ray walks the voxel copy as GI's rays do
// (RavenTraceVoxels) and shows the first voxel it meets: its colour, shaded by the face it was entered through so the
// voxels read as blocks, plus its emitted light. The output pass shows values as display values (RAVEN_SHOW_VALUES), so
// the linear colour is encoded first and reads as the surface's texture does. It writes the voxel's depth, so temporal
// anti-aliasing follows the camera over it, and leaves the motion to the camera.
#include "Raven/Common.hlsli"
#include "Raven/Frame.hlsli"
#include "Raven/Voxels.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

// VulkanVoxels::ViewConstants: from clip space to world space, the inverse of the frame's view-projection, jitter
// included.
struct VoxelViewConstants
{
	float4 ClipToWorld[4];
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

VoxelViewOutput PSMain(float4 position : SV_Position)
{
	const float2 clip = position.xy * RavenFrameData.Jitter.zw * 2.0 - 1.0;
	// Reverse-Z (docs/VisualQualityDesign.md, T5): 1 is the near plane. Two points give the ray for any projection.
	const float3 origin = Unproject(clip, 1.0);
	const float3 direction = normalize(Unproject(clip, 0.5) - origin);

	VoxelViewOutput output;
	output.Color = float4(0.02, 0.02, 0.03, 1.0);
	output.Motion = RavenCameraMotion;
	output.Depth = 0.0;
	const RavenVoxelHit hit = RavenTraceVoxels(origin, direction, 1.0e5, RavenFrameData.VoxelLevels);
	if (!hit.Hit)
		return output;
	// Lit from above (Z up): tops brightest, then the x faces, then the y faces, then undersides.
	const float3 n = hit.Normal;
	const float shade = n.z > 0.5 ? 1.0 : n.z < -0.5 ? 0.45 : abs(n.x) > 0.5 ? 0.8 : 0.65;
	const float3 emitted = min(RavenLoadVoxelEmission(hit.Level, hit.Cell) * RavenFrameData.Exposure.x, 1.0);
	output.Color = float4(RavenEncodeSrgb(saturate(RavenLoadVoxel(hit.Level, hit.Cell).rgb * shade + emitted)), 1.0);
	const float3 surface = origin + direction * hit.Distance;
	const float4 projected = RavenFrameData.ViewProjection[0] * surface.x + RavenFrameData.ViewProjection[1] * surface.y +
		RavenFrameData.ViewProjection[2] * surface.z + RavenFrameData.ViewProjection[3];
	output.Depth = saturate(projected.z / projected.w);
	return output;
}
