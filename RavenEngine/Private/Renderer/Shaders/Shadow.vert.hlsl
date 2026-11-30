// The shadow pass's vertex program (docs/VisualQualityDesign.md, T8): only the position in the cascade
// RavenView names, and the texture coordinates and material the cut-out program needs. Material shaders
// with a vertex offset cast with their own program instead (Color.vert.hlsl).

#include "GpuScene.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<FrameData> RavenFrameData;
[[vk::binding(RAVEN_SCENE_OBJECTS, 2)]] StructuredBuffer<ObjectData> Objects;
[[vk::binding(RAVEN_SCENE_VISIBLE, 2)]] StructuredBuffer<uint> Visible;

// 1 to 4: the cascade being drawn.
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

VertexOutput VSMain(VertexInput input, uint instance : SV_InstanceID)
{
	const ObjectData object = Objects[Visible[instance]];
	const float4 local = float4(input.Position, 1.0);
	const float3 world = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	const uint cascade = (RavenView.Index - 1) * 4;
	VertexOutput output;
	output.Position = RavenFrameData.ShadowViewProjection[cascade] * world.x +
		RavenFrameData.ShadowViewProjection[cascade + 1] * world.y +
		RavenFrameData.ShadowViewProjection[cascade + 2] * world.z + RavenFrameData.ShadowViewProjection[cascade + 3];
	output.UV = input.UV;
	output.Material = object.Material;
	return output;
}
