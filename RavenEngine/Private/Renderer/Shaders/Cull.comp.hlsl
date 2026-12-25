#include "GpuScene.hlsli"

// Frustum culling into per-group indirect commands (docs/GpuDrivenDesign.md, G5;
// docs/RenderingContentDesign.md, B0 contract 3), each object into the command of the mesh LOD that looks the same
// as the full mesh in this view (docs/CrowdsDesign.md, CR2).
[[vk::binding(RAVEN_SCENE_OBJECTS, 0)]] StructuredBuffer<RavenObjectData> Objects;
[[vk::binding(RAVEN_SCENE_VISIBLE, 0)]] RWStructuredBuffer<uint> Visible;
[[vk::binding(RAVEN_SCENE_MESHES, 0)]] StructuredBuffer<RavenMeshData> Meshes;
[[vk::binding(RAVEN_SCENE_COMMANDS, 0)]] RWStructuredBuffer<RavenDrawCommand> Commands;
[[vk::binding(RAVEN_SCENE_UPLOAD, 0)]] ByteAddressBuffer Upload;

struct CullConstants
{
	// The view's planes in the upload ring, float4 each with visible bounds where dot + w >= 0: a camera's
	// frustum (Renderer/Visibility.hpp) or a shadow cascade's caster volume (docs/VisualQualityDesign.md, T8).
	uint PlaneOffset;
	uint PlaneCount;
	uint ObjectCount;
	// RAVEN_CULL_* (Raven/Limits.hlsli): a shadow view skips objects that cast no shadow; the camera skips those that
	// only cast one; the outline view keeps only outlined objects the camera draws (docs/VisualQualityDesign.md, V8); the
	// voxel copy skips those kept out of it (docs/CrowdsDesign.md, CR4).
	uint Kind;
	// How far a LOD's surface may stray in this view, in metres: ErrorBase plus ErrorSlope for each metre between
	// Eye and the object. Both 0 draw every mesh in full.
	float3 Eye;
	float ErrorBase;
	float ErrorSlope;
	// Skips objects whose box is, corner to corner, less than this many times what a LOD may stray there: casters too
	// small for the view's shadow map (CR4). 0 skips none.
	float SmallestSize;
};

[[vk::push_constant]] CullConstants Cull;

// The simplest LOD that strays less than `allowed`, in metres.
uint PickLod(RavenObjectData object, RavenMeshData mesh, float allowed)
{
	// The object may scale each axis on its own; the largest scale bounds the error.
	const float3x3 model = float3x3(object.World[0].xyz, object.World[1].xyz, object.World[2].xyz);
	const float scale = sqrt(max(dot(model._m00_m10_m20, model._m00_m10_m20),
		max(dot(model._m01_m11_m21, model._m01_m11_m21), dot(model._m02_m12_m22, model._m02_m12_m22))));
	uint lod = mesh.LodCount - 1u;
	while (lod > 0u && !(mesh.LodErrors[lod - 1u] * scale < allowed))
		--lod;
	return lod;
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint slot = id.x;
	if (slot >= Cull.ObjectCount)
		return;
	const RavenObjectData object = Objects[slot];
	const uint skipped = RAVEN_OBJECT_HIDDEN |
		(Cull.Kind == RAVEN_CULL_SHADOW ? RAVEN_OBJECT_NO_SHADOW : RAVEN_OBJECT_SHADOW_ONLY) |
		(Cull.Kind == RAVEN_CULL_VOXELS ? RAVEN_OBJECT_NO_BOUNCE : 0u);
	if ((object.Flags & skipped) != 0 || (Cull.Kind == RAVEN_CULL_OUTLINE && object.Outline == 0u))
		return;
	const RavenMeshData mesh = Meshes[object.Group];
	if (mesh.LodCount == 0)
		return;
	const float4 local = float4(mesh.Center.xyz, 1.0);
	const float3 center = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	// Center.w is the world-space bound of a material's vertex offset (B0 contract 2).
	const float3 extent = float3(dot(abs(object.World[0].xyz), mesh.HalfExtent),
		dot(abs(object.World[1].xyz), mesh.HalfExtent), dot(abs(object.World[2].xyz), mesh.HalfExtent)) +
		mesh.Center.w;
	for (uint plane = 0; plane < Cull.PlaneCount; ++plane)
	{
		const float4 p = asfloat(Upload.Load4(Cull.PlaneOffset + plane * 16u));
		const float distance = dot(p.xyz, center) + p.w;
		const float radius = dot(abs(p.xyz), extent);
		// Keep touching bounds, with the CPU path's relative tolerance.
		const float tolerance = 1.0e-4 * max(1.0, max(abs(distance), radius));
		if (distance + radius < -tolerance)
			return;
	}
	const float allowed = Cull.ErrorBase + Cull.ErrorSlope * length(max(abs(Cull.Eye - center) - extent, 0.0));
	if (2.0 * length(extent) < Cull.SmallestSize * allowed)
		return;
	const uint command = mesh.CommandIndex + PickLod(object, mesh, allowed);
	uint index;
	InterlockedAdd(Commands[command].InstanceCount, 1u, index);
	Visible[Commands[command].FirstInstance + index] = slot;
}
