// The shadow pass's vertex program (docs/VisualQualityDesign.md, T8): only the position in the cascade
// RavenView names, and the texture coordinates and material the cut-out program needs. Material shaders
// with a vertex offset cast with their own program instead (Color.vert.hlsl).

#include "Raven/Frame.hlsli"
#include "SkinnedVertex.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
[[vk::binding(4, 1)]] StructuredBuffer<RavenShadowMatrix> RavenShadowMatrices;
[[vk::binding(RAVEN_SCENE_OBJECTS, 2)]] StructuredBuffer<RavenObjectData> Objects;
[[vk::binding(RAVEN_SCENE_VISIBLE, 2)]] StructuredBuffer<uint> Visible;
[[vk::binding(RAVEN_SCENE_MESHES, 2)]] StructuredBuffer<RavenMeshData> Meshes;
[[vk::binding(RAVEN_SCENE_SKINNED_VERTICES, 2)]] ByteAddressBuffer SkinnedVertices;

// 1 to 4: the cascade being drawn; from RAVEN_FIRST_LOCAL_SHADOW_VIEW on, a local light's shadow tile (V6b).
struct RavenViewConstants
{
	uint Index;
};
[[vk::push_constant]] RavenViewConstants RavenView;

struct VertexInput
{
	[[vk::location(0)]] float3 Position : POSITION;
	[[vk::location(3)]] float2 UV : TEXCOORD0;
};

struct VertexOutput
{
	float4 Position : SV_Position;
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
};

// A local light's tile clips at its near plane, which depth clamp turns off: a caster reaching behind the light (a wall
// beside it) would otherwise land in the wrong texels and let the light through (docs/GlobalIlluminationDesign.md, G8).
// The cascades keep the clamp, their casters nearer the sun flattened onto the near plane.
VertexOutput VSMain(VertexInput input, uint vertex : SV_VertexID, uint instance : SV_InstanceID,
	out float clipDistance : SV_ClipDistance0)
{
	const RavenObjectData object = Objects[Visible[instance]];
	uint skinned;
	const float4 local = float4(RavenFindSkinnedVertex(object, Meshes, vertex, skinned) ?
		RavenSkinnedPosition(SkinnedVertices, skinned) : input.Position, 1.0);
	const float3 world = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	VertexOutput output;
	if (RavenView.Index < RAVEN_FIRST_LOCAL_SHADOW_VIEW)
	{
		const uint cascade = (RavenView.Index - 1) * 4;
		output.Position = RavenFrameData.ShadowViewProjection[cascade] * world.x +
			RavenFrameData.ShadowViewProjection[cascade + 1] * world.y +
			RavenFrameData.ShadowViewProjection[cascade + 2] * world.z + RavenFrameData.ShadowViewProjection[cascade + 3];
		clipDistance = 1.0;
	}
	else
	{
		const RavenShadowMatrix matrix = RavenShadowMatrices[RavenView.Index - RAVEN_FIRST_LOCAL_SHADOW_VIEW];
		output.Position = matrix.Columns[0] * world.x + matrix.Columns[1] * world.y + matrix.Columns[2] * world.z +
			matrix.Columns[3];
		// Reverse-Z (docs/VisualQualityDesign.md, T5): the near plane is z = w.
		clipDistance = output.Position.w - output.Position.z;
	}
	output.UV = input.UV;
	output.Material = object.Material;
	return output;
}
