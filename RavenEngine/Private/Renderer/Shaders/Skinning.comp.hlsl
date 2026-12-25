// Skins the frame's characters (docs/SkeletalAnimationDesign.md, A3): each mesh's stored vertices, moved by a palette, go
// into a range of the skinned vertices, where every pass's vertex program finds them (SkinnedVertex.hlsli).
// Where the vertices were in the last frame is kept for the motion vectors. One dispatch covers every mesh: a group
// skins up to RAVEN_SKINNING_GROUP vertices of one of them.
#include "SkinnedVertex.hlsli"

// The mesh pool's vertices, RAVEN_VERTEX_* apart.
[[vk::binding(0, 0)]] ByteAddressBuffer Vertices;
// SkinVertex: four palette entries, then their weights in 255ths, one byte each.
[[vk::binding(1, 0)]] ByteAddressBuffer Skins;
// The frame's upload ring: the palettes' SkinMatrix rows, a RavenSkinnedMesh per mesh, and each group's mesh.
[[vk::binding(2, 0)]] ByteAddressBuffer Upload;
// float3 each.
[[vk::binding(3, 0)]] RWByteAddressBuffer PreviousPositions;
[[vk::binding(4, 0)]] RWByteAddressBuffer SkinnedVertices;

// VulkanSkinning.cpp's SkinnedMeshRecord.
struct RavenSkinnedMesh
{
	// First elements: the mesh's vertices, the skinned copy, the influences and the previous positions.
	uint Source;
	uint Target;
	uint Skin;
	uint Previous;
	// The palette's byte offset in the ring.
	uint MatrixOffset;
	uint VertexCount;
	// RAVEN_SKINNING_* bits. While the copy holds nothing, the vertices have not moved.
	uint Flags;
	uint FirstGroup;
};

struct SkinningConstants
{
	// Byte offsets in the ring: the meshes, and one uint per group naming its mesh.
	uint MeshOffset;
	uint GroupOffset;
	uint GroupCount;
	uint Padding;
};

[[vk::push_constant]] SkinningConstants Skinning;

[numthreads(RAVEN_SKINNING_GROUP, 1, 1)]
void CSMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
	const uint group = groupId.y * RAVEN_SKINNING_ACROSS + groupId.x;
	if (group >= Skinning.GroupCount)
		return;
	const RavenSkinnedMesh mesh = Upload.Load<RavenSkinnedMesh>(Skinning.MeshOffset +
		Upload.Load(Skinning.GroupOffset + group * 4u) * 32u);
	const uint vertex = (group - mesh.FirstGroup) * RAVEN_SKINNING_GROUP + thread;
	if (vertex >= mesh.VertexCount)
		return;
	const uint source = (mesh.Source + vertex) * RAVEN_VERTEX_STRIDE;
	const uint target = mesh.Target + vertex;
	const uint2 influences = Skins.Load2((mesh.Skin + vertex) * 8u);
	// The weighted palette rows; the weights sum to 255.
	float3x4 moved = (float3x4)0;
	for (uint slot = 0; slot < 4; ++slot)
	{
		const uint weight = (influences.y >> (slot * 8u)) & 0xffu;
		if (weight == 0)
			continue;
		const uint matrixOffset = mesh.MatrixOffset + ((influences.x >> (slot * 8u)) & 0xffu) * 48u;
		const float3x4 joint = float3x4(asfloat(Upload.Load4(matrixOffset)), asfloat(Upload.Load4(matrixOffset + 16u)),
			asfloat(Upload.Load4(matrixOffset + 32u)));
		moved += joint * (weight / 255.0);
	}
	RavenSkinnedVertex skinned;
	skinned.Position = mul(moved, float4(asfloat(Vertices.Load3(source + RAVEN_VERTEX_POSITION)), 1.0));

	// The skinned copy still holds the last frame's position.
	if ((mesh.Flags & RAVEN_SKINNING_SHARED) == 0)
		PreviousPositions.Store3((mesh.Previous + vertex) * 12u, (mesh.Flags & RAVEN_SKINNING_FIRST) != 0 ?
			asuint(skinned.Position) : SkinnedVertices.Load3(target * RAVEN_SKINNED_STRIDE));

	// Directions turn with the joints. The linear part serves normals too, which is exact while joints do not stretch a
	// mesh unevenly; one that collapses to nothing keeps its own direction.
	const float3 storedNormal = asfloat(Vertices.Load3(source + RAVEN_VERTEX_NORMAL));
	const float3 normal = mul((float3x3)moved, storedNormal);
	const float normalLength2 = dot(normal, normal);
	skinned.Normal = normalLength2 > 0.0 ? normal * rsqrt(normalLength2) : storedNormal;
	const float4 storedTangent = asfloat(Vertices.Load4(source + RAVEN_VERTEX_TANGENT));
	const float3 tangent = mul((float3x3)moved, storedTangent.xyz);
	const float tangentLength2 = dot(tangent, tangent);
	skinned.Tangent = float4(tangentLength2 > 0.0 ? tangent * rsqrt(tangentLength2) : storedTangent.xyz, storedTangent.w);
	RavenStoreSkinnedVertex(SkinnedVertices, target, skinned);
}
