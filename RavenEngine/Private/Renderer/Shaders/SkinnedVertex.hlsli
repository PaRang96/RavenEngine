// The vertices skinning writes (Skinning.comp.hlsl) and every vertex program that draws objects reads (docs/CrowdsDesign.md,
// CR3): RAVEN_SKINNED_STRIDE bytes each, only what a pose changes. The command names the mesh as it is stored, so its
// indices, colors and texture coordinates come from there.
#ifndef RAVEN_SKINNED_VERTEX_HLSLI
#define RAVEN_SKINNED_VERTEX_HLSLI

#include "GpuScene.hlsli"
#include "Raven/Common.hlsli"

struct RavenSkinnedVertex
{
	float3 Position;
	float3 Normal;
	// The bitangent's sign in w, as in a stored vertex.
	float4 Tangent;
};

// A direction as two whole numbers of `limit` steps each way, half a step off at most.
uint2 RavenPackDirection(float3 direction, float limit)
{
	return uint2(int2(round(RavenOctahedralEncode(direction) * limit)) + int2(limit, limit));
}

float3 RavenUnpackDirection(uint2 packed, float limit)
{
	return RavenOctahedralDecode(float2(packed) / limit - 1.0);
}

void RavenStoreSkinnedVertex(RWByteAddressBuffer vertices, uint index, RavenSkinnedVertex vertex)
{
	const uint2 normal = RavenPackDirection(vertex.Normal, 32767.0);
	const uint2 tangent = RavenPackDirection(vertex.Tangent.xyz, 16383.0);
	vertices.Store3(index * RAVEN_SKINNED_STRIDE, asuint(vertex.Position));
	vertices.Store2(index * RAVEN_SKINNED_STRIDE + 12u, uint2(normal.x | normal.y << 16u,
		tangent.x | tangent.y << 15u | (vertex.Tangent.w < 0.0 ? 0x80000000u : 0u)));
}

float3 RavenSkinnedPosition(ByteAddressBuffer vertices, uint index)
{
	return asfloat(vertices.Load3(index * RAVEN_SKINNED_STRIDE));
}

RavenSkinnedVertex RavenLoadSkinnedVertex(ByteAddressBuffer vertices, uint index)
{
	const uint2 directions = vertices.Load2(index * RAVEN_SKINNED_STRIDE + 12u);
	RavenSkinnedVertex vertex;
	vertex.Position = RavenSkinnedPosition(vertices, index);
	vertex.Normal = RavenUnpackDirection(uint2(directions.x & 0xffffu, directions.x >> 16u), 32767.0);
	vertex.Tangent = float4(RavenUnpackDirection(uint2(directions.y & 0x7fffu, directions.y >> 15u & 0x7fffu), 16383.0),
		directions.y >> 31u != 0u ? -1.0 : 1.0);
	return vertex;
}

// Whether the object draws a skinned copy of its mesh; `index` is then this vertex's place in it. `vertex` is
// SV_VertexID, the Vulkan vertex index, which includes the command's vertexOffset.
bool RavenFindSkinnedVertex(RavenObjectData object, StructuredBuffer<RavenMeshData> meshes, uint vertex, out uint index)
{
	index = 0u;
	if ((object.Flags & RAVEN_OBJECT_SKINNED) == 0)
		return false;
	const RavenMeshData mesh = meshes[object.Group];
	if (mesh.Skin == 0)
		return false;
	index = (mesh.Skin & ~RAVEN_SHARED_SKIN) - 1u + vertex - uint(mesh.VertexOffset);
	return true;
}

#endif
