#ifndef RAVEN_CULL_HLSLI
#define RAVEN_CULL_HLSLI

#include "GpuScene.hlsli"

// What both culling programs share: Cull.comp.hlsl, which culls every view but the camera's late list, and
// CullLate.comp.hlsl, which culls that list against the depth pyramid (docs/CrowdsDesign.md, section 21). Only the late
// program writes the marks, so the views culled together in one pass share no written buffer.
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
	// RAVEN_OCCLUSION_* (Raven/Limits.hlsli): the camera's early list keeps what it drew in the previous frame; its late
	// list, culled by CullLate.comp.hlsl, tests the rest against the depth pyramid and marks every object for the next
	// frame (section 21).
	uint Phase;
	// The late list's: where the four rows of the matrix the depth was drawn with are in the upload ring, and the depth
	// image's size, which the pyramid's follows.
	uint OcclusionOffset;
	uint DepthWidth;
	uint DepthHeight;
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

// An object the view may draw: its record and mesh, its world box, and how far a LOD may stray there.
struct RavenCullBox
{
	RavenObjectData Object;
	RavenMeshData Mesh;
	float3 Center;
	float3 Extent;
	float Allowed;
};

// Whether the view draws slot's object as far as its flags, its frustum and its size go; box is set when it does.
bool RavenCullInView(uint slot, out RavenCullBox box)
{
	box = (RavenCullBox)0;
	box.Object = Objects[slot];
	const uint skipped = RAVEN_OBJECT_HIDDEN |
		(Cull.Kind == RAVEN_CULL_SHADOW ? RAVEN_OBJECT_NO_SHADOW : RAVEN_OBJECT_SHADOW_ONLY) |
		(Cull.Kind == RAVEN_CULL_VOXELS ? RAVEN_OBJECT_NO_BOUNCE : 0u);
	if ((box.Object.Flags & skipped) != 0 || (Cull.Kind == RAVEN_CULL_OUTLINE && box.Object.Outline == 0u))
		return false;
	box.Mesh = Meshes[box.Object.Group];
	if (box.Mesh.LodCount == 0)
		return false;
	const float4 local = float4(box.Mesh.Center.xyz, 1.0);
	const RavenObjectData object = box.Object;
	box.Center = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	// Center.w is the world-space bound of a material's vertex offset (B0 contract 2).
	box.Extent = float3(dot(abs(object.World[0].xyz), box.Mesh.HalfExtent), dot(abs(object.World[1].xyz), box.Mesh.HalfExtent),
		dot(abs(object.World[2].xyz), box.Mesh.HalfExtent)) + box.Mesh.Center.w;
	for (uint plane = 0; plane < Cull.PlaneCount; ++plane)
	{
		const float4 p = asfloat(Upload.Load4(Cull.PlaneOffset + plane * 16u));
		const float distance = dot(p.xyz, box.Center) + p.w;
		const float radius = dot(abs(p.xyz), box.Extent);
		// Keep touching bounds, with the CPU path's relative tolerance.
		const float tolerance = 1.0e-4 * max(1.0, max(abs(distance), radius));
		if (distance + radius < -tolerance)
			return false;
	}
	box.Allowed = Cull.ErrorBase + Cull.ErrorSlope * length(max(abs(Cull.Eye - box.Center) - box.Extent, 0.0));
	return !(2.0 * length(box.Extent) < Cull.SmallestSize * box.Allowed);
}

// Adds slot's object to the command of the LOD the view draws it with.
void RavenCullAppend(uint slot, RavenCullBox box)
{
	const uint command = box.Mesh.CommandIndex + PickLod(box.Object, box.Mesh, box.Allowed);
	uint index;
	InterlockedAdd(Commands[command].InstanceCount, 1u, index);
	Visible[Commands[command].FirstInstance + index] = slot;
}

#endif
