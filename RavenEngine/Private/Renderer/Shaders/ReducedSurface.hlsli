// The view's surfaces as the passes on them see them (docs/GlobalIlluminationDesign.md, G3, G5, GI-G step 6). The light
// pass and the reflections run at ambient occlusion's reduced size (ProbeLight.comp.hlsl, Reflections.comp.hlsl): each
// texel stands for the top-left pixel of its block, as ambient occlusion's do, so the scene pass weighs them all by the
// same depths when it upsamples them (RavenReducedLighting). The screen probes and their filter read full-resolution
// pixels (SurfaceAtPixel; ScreenProbes.comp.hlsl, ScreenProbeFilter.comp.hlsl). The surface and its normal are rebuilt
// from the depth prepass, without the normal map. Include after the frame uniform.
#ifndef RAVEN_REDUCED_SURFACE_HLSLI
#define RAVEN_REDUCED_SURFACE_HLSLI

// VulkanProbes::SurfaceConstants.
struct ReducedSurfaceConstants
{
	// From clip space to world space, the inverse of the frame's view-projection, jitter included.
	float4 ClipToWorld[4];
	// The scene depth's bindless element and its size.
	uint Depth;
	uint Width;
	uint Height;
	// A count of frames, which turns the traced rays, and the previous frame's lit image, which the traced passes reuse
	// where it shows what their rays hit (0 for none).
	uint Frame;
	uint Previous;
	// The screen-probe gather's (GI-G step 6, ScreenProbes.hlsli): the probes' image that the pass reads (the filter's
	// input, or its output for the light pass), the previous frame's light and depth, which the light pass keeps as
	// history (0 for none), and the pixels along each side of a probe's tile, for the passes that place or read probes.
	uint Probes;
	uint History;
	uint PreviousDepth;
	uint Tile;
	uint3 Padding;
};
[[vk::push_constant]] ReducedSurfaceConstants Constants;

// The depth at a full-resolution pixel, 0 (the far plane, reverse-Z) outside the image.
float DepthAt(int2 pixel)
{
	if (any(pixel < 0) || pixel.x >= int(Constants.Width) || pixel.y >= int(Constants.Height))
		return 0.0;
	return RavenTextures[Constants.Depth].Load(int3(pixel, 0)).r;
}

float3 WorldAt(int2 pixel, float depth)
{
	const float2 clip = (float2(pixel) + 0.5) / float2(Constants.Width, Constants.Height) * 2.0 - 1.0;
	const float4 world = Constants.ClipToWorld[0] * clip.x + Constants.ClipToWorld[1] * clip.y +
		Constants.ClipToWorld[2] * depth + Constants.ClipToWorld[3];
	return world.xyz / world.w;
}

// The step to the neighbour on one axis whose depth continues the surface best: the nearer in depth of the two, so
// an edge does not bend the normal. Zero where neither side has a surface.
float3 SurfaceStep(int2 pixel, int2 offset, float depth, float3 position)
{
	const float before = DepthAt(pixel - offset);
	const float after = DepthAt(pixel + offset);
	const bool useAfter = after != 0.0 && (before == 0.0 || abs(after - depth) <= abs(before - depth));
	if (useAfter)
		return WorldAt(pixel + offset, after) - position;
	if (before != 0.0)
		return position - WorldAt(pixel - offset, before);
	return float3(0.0, 0.0, 0.0);
}

// Full-resolution pixels along each side of an output texel of width outputWidth.
int ReducedBlock(uint outputWidth)
{
	return int((Constants.Width + outputWidth - 1u) / outputWidth);
}

struct ReducedSurface
{
	// False for the sky, where the depth is the far plane.
	bool Found;
	float3 Position;
	// Unit, facing the viewer.
	float3 Normal;
	// Unit, from the surface toward the camera, and the distance between them.
	float3 ToViewer;
	float Distance;
};

// The surface at a full-resolution pixel, its normal from the depths step pixels away.
ReducedSurface SurfaceAtPixel(int2 pixel, int step)
{
	ReducedSurface surface;
	const float depth = DepthAt(pixel);
	surface.Found = depth != 0.0;
	surface.Position = 0.0;
	surface.Normal = float3(0.0, 0.0, 1.0);
	surface.ToViewer = float3(0.0, 0.0, 1.0);
	surface.Distance = -1.0;
	if (!surface.Found)
		return surface;
	surface.Position = WorldAt(pixel, depth);
	const float3 fromViewer = surface.Position - RavenSeenFrom(RavenFrameData, surface.Position);
	surface.Distance = length(fromViewer);
	surface.ToViewer = -fromViewer / max(surface.Distance, 1.0e-6);
	const float3 across = SurfaceStep(pixel, int2(step, 0), depth, surface.Position);
	const float3 down = SurfaceStep(pixel, int2(0, step), depth, surface.Position);
	float3 normal = cross(across, down);
	const float length2 = dot(normal, normal);
	normal = length2 > 1.0e-20 ? normal * rsqrt(length2) : surface.ToViewer;
	surface.Normal = dot(normal, surface.ToViewer) < 0.0 ? -normal : normal;
	return surface;
}

ReducedSurface ReducedSurfaceAt(int2 texel, int block)
{
	return SurfaceAtPixel(texel * block, block);
}

// A point's place in this frame's view and in the previous frame's, in clip space.
float4 ClipOf(float3 position)
{
	return RavenFrameData.ViewProjection[0] * position.x + RavenFrameData.ViewProjection[1] * position.y +
		RavenFrameData.ViewProjection[2] * position.z + RavenFrameData.ViewProjection[3];
}
float4 PreviousClipOf(float3 position)
{
	return RavenFrameData.PreviousViewProjection[0] * position.x + RavenFrameData.PreviousViewProjection[1] * position.y +
		RavenFrameData.PreviousViewProjection[2] * position.z + RavenFrameData.PreviousViewProjection[3];
}

// An integer hash (Wang's), from which the traced passes turn their rays each frame.
uint SurfaceHash(uint value)
{
	value = (value ^ 61u) ^ (value >> 16);
	value *= 9u;
	value ^= value >> 4;
	value *= 0x27d4eb2du;
	value ^= value >> 15;
	return value;
}

#endif
