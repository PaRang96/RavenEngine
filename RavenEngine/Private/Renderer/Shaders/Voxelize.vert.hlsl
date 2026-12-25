// The voxel copy's vertex program (docs/GlobalIlluminationDesign.md, G1). The level's culled meshes are drawn three
// times into a pass without attachments, looking along x, along y and along z, each covering the level's square with
// one pixel per voxel, so every surface meets at least one view square-on; the fragment program writes the voxel each
// pixel falls in. The M1 has no geometry shader to pick one axis per triangle, so each draws all three.
#include "Raven/Material.hlsli"
#include "Raven/Voxels.hlsli"
#include "SkinnedVertex.hlsli"

// VulkanVoxels::VoxelizeConstants. RecordDraw pushes the axis as the view index.
struct RavenVoxelizeConstants
{
	// 0 looks along x, 1 along y, 2 along z.
	uint Axis;
	uint Level;
	// The level's cells this fill writes, from x to y, packed 8 bits an axis (RavenUnpackVoxelCells).
	uint2 Region;
	// The level's lowest corner in world space, and its voxel size in metres in W.
	float4 Origin;
};
[[vk::push_constant]] RavenVoxelizeConstants RavenVoxelize;

[[vk::binding(RAVEN_SCENE_OBJECTS, 2)]] StructuredBuffer<RavenObjectData> Objects;
[[vk::binding(RAVEN_SCENE_VISIBLE, 2)]] StructuredBuffer<uint> Visible;
[[vk::binding(RAVEN_SCENE_MESHES, 2)]] StructuredBuffer<RavenMeshData> Meshes;
[[vk::binding(RAVEN_SCENE_SKINNED_VERTICES, 2)]] ByteAddressBuffer SkinnedVertices;

struct VertexInput
{
	[[vk::location(0)]] float3 Position : POSITION;
	[[vk::location(1)]] float3 Color : COLOR0;
	[[vk::location(3)]] float2 UV : TEXCOORD0;
};

RavenVoxelizeVarying VSMain(VertexInput input, uint vertex : SV_VertexID, uint instance : SV_InstanceID,
	out float4 clipPosition : SV_Position)
{
	const uint slot = Visible[instance];
	const RavenObjectData object = Objects[slot];
	const RavenMaterialData material = RavenMaterials[object.Material];
	uint skinned;
	const float4 local = float4(RavenFindSkinnedVertex(object, Meshes, vertex, skinned) ?
		RavenSkinnedPosition(SkinnedVertices, skinned) : input.Position, 1.0);
	const float3 world = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	RavenVoxelizeVarying output;
	output.Voxel = (world - RavenVoxelize.Origin.xyz) / RavenVoxelize.Origin.w;
	// The two other axes span the square and the axis itself is the depth, so the level's box is the clip volume.
	const float3 unit = output.Voxel / RAVEN_VOXEL_RESOLUTION;
	const float3 view = RavenVoxelize.Axis == 0 ? unit.yzx : RavenVoxelize.Axis == 1 ? unit.zxy : unit;
	clipPosition = float4(view.xy * 2.0 - 1.0, view.z, 1.0);
	output.Color = input.Color * object.Tint.rgb * material.BaseColor.rgb;
	output.UV = input.UV;
	output.Texture = material.Textures.x;
	output.Material = object.Material;
	output.Level = RavenVoxelize.Level;
	output.Region = RavenVoxelize.Region;
	output.Base = RavenVoxelBase(RavenVoxelize.Origin);
	return output;
}
