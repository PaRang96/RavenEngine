// GPU-resident scene records (docs/GpuDrivenDesign.md, G2/G3/G5). They mirror
// Renderer/RenderWorldState.hpp and Renderer/Vulkan/VulkanGpuScene.hpp; std430 layout.
#ifndef RAVEN_GPU_SCENE_HLSLI
#define RAVEN_GPU_SCENE_HLSLI

#include "Raven/Limits.hlsli"

struct RavenObjectData
{
	float4 World[3];
	float4 Normal[3];
	float4 Tint;
	uint Group;
	uint Material;
	// RAVEN_OBJECT_* bits (Raven/Limits.hlsli).
	uint Flags;
	// The outline word, 0 for none (RAVEN_OUTLINE_* in Raven/Limits.hlsli; docs/VisualQualityDesign.md, V8).
	uint Outline;
};

struct RavenMaterialData
{
	float4 BaseColor;
	// Bindless elements; x is the base color.
	uint4 Textures;
	uint4 Samplers;
	// RAVEN_MATERIAL_* bits (Raven/Limits.hlsli): lit, and cut out below AlphaCutoff.
	uint Flags;
	uint ValueOffset;
	uint ValueCount;
	float AlphaCutoff;
	// Metallic, perceptual roughness, normal-map scale, occlusion strength. Textures y, z and w are the
	// normal, occlusion-roughness-metallic and emissive maps; element 0 means none.
	float4 Surface;
	// Linear emissive color, and its luminance in cd/m² in w.
	float4 Emissive;
	// Texture coordinates become uv * xy + zw.
	float4 UvTransform;
};

struct RavenMeshData
{
	// The mesh's LODs (docs/CrowdsDesign.md, CR2), the full mesh first; 0 for a group that draws nothing.
	uint LodCount;
	int VertexOffset;
	// The full mesh's indirect command, followed by one for each simpler LOD; commands are contiguous per pipeline. Groups
	// that differ only in their skin share them.
	uint CommandIndex;
	// The first of the group's skinned vertices (SkinnedVertex.hlsli), plus 1, with RAVEN_SHARED_SKIN when its objects
	// share them; 0 for a group that draws its mesh as stored.
	uint Skin;
	float4 Center;
	float3 HalfExtent;
	// A shared skin: how many vertices it has, those of the LODs it was skinned for. A skin of one object: its first
	// element of the previous positions.
	uint SkinDetail;
	// How far each simpler LOD strays from the full mesh, in the object's space.
	float4 LodErrors;
};

// VkDrawIndexedIndirectCommand.
struct RavenDrawCommand
{
	uint IndexCount;
	uint InstanceCount;
	uint FirstIndex;
	int VertexOffset;
	uint FirstInstance;
};

// One set shared by the culling passes (set 0) and the lit pipeline (set 2).
#define RAVEN_SCENE_OBJECTS 0
#define RAVEN_SCENE_VISIBLE 1
#define RAVEN_SCENE_MATERIALS 2
#define RAVEN_SCENE_MESHES 3
#define RAVEN_SCENE_COMMANDS 4
#define RAVEN_SCENE_OBJECT_BYTES 5
#define RAVEN_SCENE_UPLOAD 6
// The materials' float4 values, which ValueOffset and ValueCount index (B0 contract 1).
#define RAVEN_SCENE_MATERIAL_VALUES 7
// The object records as the previous frame drew them, for motion vectors (docs/VisualQualityDesign.md, V-C).
#define RAVEN_SCENE_PREVIOUS_OBJECTS 8
// Skinned vertices' positions in the previous frame, float3 each in their object's space, for motion vectors
// (docs/SkeletalAnimationDesign.md, T6).
#define RAVEN_SCENE_PREVIOUS_POSITIONS 9
// The skinned vertices (SkinnedVertex.hlsli).
#define RAVEN_SCENE_SKINNED_VERTICES 10

#endif
