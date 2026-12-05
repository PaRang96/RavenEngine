// Developer debug lines, such as the collider view (docs/GameServicesDesign.md, FD-32).
// Only the frame uniform's view-projection is read; the rest of RavenFrameRecord keeps its layout.
#include "Raven/Frame.hlsli"

[[vk::binding(0, 0)]] ConstantBuffer<RavenFrameRecord> Frame;

struct VertexInput
{
	[[vk::location(0)]] float3 Position : POSITION;
	// DebugLineVertex::Color, unpacked from RGBA8.
	[[vk::location(1)]] float4 Color : COLOR0;
};

struct VertexOutput
{
	float4 Position : SV_Position;
	[[vk::location(0)]] float4 Color : COLOR0;
};

// The share of a line's depth it is pulled toward the camera; small enough that an orthographic camera with a
// 100 m far plane moves near lines by at most 2.5 cm.
static const float RavenDebugLineDepthNudge = 2.5e-4;

VertexOutput VSMain(VertexInput input)
{
	VertexOutput output;
	output.Position = Frame.ViewProjection[0] * input.Position.x + Frame.ViewProjection[1] * input.Position.y
		+ Frame.ViewProjection[2] * input.Position.z + Frame.ViewProjection[3];
	// Lines on a surface, such as a collider matching its mesh, would z-fight with it: pull them a little
	// toward the camera. Line primitives get no rasterizer depth bias. Depth is reverse-Z (T5), so nearer is a
	// larger z: scaling z up pulls a line in by about k * d * (f - d) / f metres in perspective (millimetres at
	// 15 m) and k * (f - d) with an orthographic camera, leaving the far plane at 0.
	output.Position.z *= 1.0 + RavenDebugLineDepthNudge;
	output.Color = input.Color;
	return output;
}
