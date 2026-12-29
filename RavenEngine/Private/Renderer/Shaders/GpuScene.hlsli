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

// Where an object is drawn while an entity at or above it moves between two fixed steps (docs/CrowdsDesign.md,
// section 18); mirrors GpuObjectPlacement. Place.comp.hlsl writes the object's rows as its motion, blended by the
// frame, times Offset.
struct RavenPlacement
{
	float4 Offset[3];
	// The motion it follows, or RAVEN_NO_MOTION.
	uint Motion;
	// RAVEN_PLACEMENT_* bits (Raven/Limits.hlsli).
	uint Flags;
	// The held joint between the motion and Offset, or RAVEN_NO_MOTION for none.
	uint Joint;
	uint Padding;
};

// A joint something is held at, in its holder's model: a column-major matrix (Mat4).
struct RavenHeldJoint
{
	float4 Columns[4];
};

// A moving entity's world at the start and the end of the latest step; mirrors GpuMotion.
struct RavenMotion
{
	float4 From[3];
	float4 To[3];
};

#define RAVEN_NO_MOTION 0xffffffffu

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
// The placements (RavenPlacement), and the same buffer as bytes for Scatter to write; the motions (RavenMotion).
#define RAVEN_SCENE_PLACEMENTS 11
#define RAVEN_SCENE_PLACEMENT_BYTES 12
#define RAVEN_SCENE_MOTIONS 13
// The held joints (RavenHeldJoint) of this frame's pose.
#define RAVEN_SCENE_HELD_JOINTS 14
// The depth pyramid (DepthPyramid.comp.hlsl): float texels, level after level, each row after row; and each object
// slot's mark, nonzero where the camera drew it in the previous frame (docs/CrowdsDesign.md, section 21).
#define RAVEN_SCENE_PYRAMID 15
#define RAVEN_SCENE_SEEN 16

// The texels of a depth pyramid level for a depth image of depthSize: the first level is half its size, rounded up,
// and each later one half the one before. VulkanGpuScene::PyramidLevelSize is the C++ copy.
uint2 RavenPyramidSize(uint2 depthSize, uint level)
{
	return (depthSize + (2u << level) - 1u) >> (level + 1u);
}

// Where a level starts in the pyramid.
uint RavenPyramidOffset(uint2 depthSize, uint level)
{
	uint offset = 0;
	for (uint before = 0; before < level; ++before)
	{
		const uint2 size = RavenPyramidSize(depthSize, before);
		offset += size.x * size.y;
	}
	return offset;
}

#endif
