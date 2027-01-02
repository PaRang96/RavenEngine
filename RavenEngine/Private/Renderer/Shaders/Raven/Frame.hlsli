// The frame uniform at set 1 binding 0 (docs/RendererDesign.md, R4), written once per frame. It
// mirrors FrameUniformData in Renderer/Vulkan/VulkanFrameData.hpp; every shader that reads it
// declares it through this file, because the interface check compares its whole layout.
#ifndef RAVEN_FRAME_HLSLI
#define RAVEN_FRAME_HLSLI

#include "Limits.hlsli"

struct RavenFrameRecord
{
	float4 ViewProjection[4];
	float4 View[4];
	float4 CameraPosition;
	// The sun's travel direction (docs/VisualQualityDesign.md, V-D).
	float4 SunDirection;
	// RGB: the sun's illuminance in lux times its color; W: the illuminance in lux.
	float4 SunIlluminance;
	// RGB: the sky's luminance in cd/m² times its color.
	float4 SkyLuminance;
	// X: the factor from cd/m² to exposed values; Y: the camera's EV100.
	float4 Exposure;
	// X: seconds since the renderer started; Y: seconds since the previous frame.
	float4 Time;
	// The sun's shadow cascades (docs/VisualQualityDesign.md, T8): four world-to-clip matrices as columns.
	float4 ShadowViewProjection[16];
	// View depth in metres where each cascade ends.
	float4 ShadowEnds;
	// View depth where each cascade starts fading into the next one, or out for the last.
	float4 ShadowBlendStarts;
	// Metres covered by one shadow texel in each cascade.
	float4 ShadowTexels;
	// X: the shadow atlas's bindless element and Y the cascade count (asuint); Z: one over the atlas's size;
	// W: one cascade's share of the atlas along each side.
	float4 Shadow;
	// X: the debug view (asuint): 0 none, 1 shadow cascades.
	float4 Debug;
	// The previous frame's view-projection without jitter, for temporal anti-aliasing's motion vectors
	// (docs/VisualQualityDesign.md, V-C) and GI's reuse of the previous frame; this frame's after a camera cut.
	float4 PreviousViewProjection[4];
	// X, Y: this frame's sub-pixel jitter in clip space, included in ViewProjection; Z, W: one over the
	// render size in pixels.
	float4 Jitter;
	// The sky's light (docs/VisualQualityDesign.md, V4), asuint: X the reflection map's bindless element, Y the
	// diffuse map's, Z the split-sum table's, W the reflection map's level count. X zero: the sky lights every
	// surface evenly with SkyLuminance.
	float4 Environment;
	// The local lights' clusters (docs/VisualQualityDesign.md, V6): X, Y the scale and bias from log2 of view depth
	// to a depth slice; Z, W a tile's size in pixels.
	float4 Clusters;
	// The projection's X and Y scales, and the clusters' near and far depth.
	float4 ClusterProjection;
	// X: the local light count, Y: 1 for a perspective camera, Z: the decal count (V8), W: 1 for the soft shadow filter,
	// 0 for the hard one (V10) (asuint).
	float4 LocalLights;
	// The local lights' shadow atlas (docs/VisualQualityDesign.md, V6b): X its bindless element and Y its tiles per row
	// (asuint), Z and W one over its width and height in texels.
	float4 LocalShadows;
	// Ambient occlusion (docs/VisualQualityDesign.md, V7): X the blurred image's bindless element (asuint), 0 for none;
	// Y how many output pixels one of its texels covers along each side, 2 at high quality (V10); Z, W its width and
	// height in texels.
	float4 AmbientOcclusion;
	// Height fog (V7): X the extinction at the base height in 1/m, 0 for no fog; Y how fast it thins with height, in
	// 1/m; Z the base height in metres; W the sun's forward scattering (Henyey-Greenstein g).
	float4 Fog;
	// RGB: the fog's albedo.
	float4 FogColor;
	// Outlines (docs/VisualQualityDesign.md, V8): X the scene depth's bindless element (asuint), for passes after the
	// scene; Z, W the projection's (2, 2) and (2, 3), which turn a depth into metres from the camera (RavenDepthToMetres).
	float4 Outline;
	// The game's screen mask (V8): X its grid's bindless element (asuint), 0 for none; Y a hidden place's brightness and
	// Z its saturation.
	float4 Mask;
	// The mask's rectangle: X, Y its lowest corner in world metres; Z, W one over its size.
	float4 MaskArea;
	// The voxel copy (docs/GlobalIlluminationDesign.md, T4, G1): each level's lowest corner in world metres and its voxel
	// size in W, 0 for a level not filled yet or a frame without the copy.
	float4 VoxelLevels[RAVEN_VOXEL_LEVELS];
	// The probe grids (T1, G2): each cascade's lowest probe's world position and the spacing in W, 0 for a cascade the
	// frame does not keep.
	float4 ProbeCascades[RAVEN_PROBE_CASCADES];
	// X, Y: the light and distance atlases' bindless elements (asuint), 0 without probes; Z: how many local lights the
	// probes' rays see (G4), the view's and then those reaching only the probes (asuint); W: the probes' light on the
	// view's surfaces, the reduced image's bindless element (G3, asuint), 0 where the scene pass lights from the sky
	// alone.
	float4 Probes;
	// Glossy reflections (G5, Reflections.comp.hlsl): X the reduced image's bindless element (asuint), 0 where the scene
	// pass reflects the sky alone; Y how many of ambient occlusion's texels along each side one of its texels stands for
	// (1, or 2 at medium quality, G6).
	float4 Reflections;
	// The probes' placements (GI-G steps 1 and 2, RavenProbePlacement): X the placement image's bindless element (asuint),
	// 0 without probes.
	float4 ProbePlacements;
};

// World to one shadow tile's clip space (V6b), as four columns.
struct RavenShadowMatrix
{
	float4 Columns[4];
};

// One local light (Renderer/Vulkan/VulkanFrameData.hpp's GpuLocalLight).
struct RavenLightData
{
	// XYZ: world position; W: range in metres.
	float4 PositionRange;
	// RGB: intensity in candela (point, sphere, spot) or luminance in cd/m² (rect), times the color; W: the shape,
	// asuint: 0 point, 1 sphere, 2 spot, 3 rect.
	float4 Color;
	// XYZ: where a spot or rect faces; W: a sphere's radius or a rect's half width.
	float4 Forward;
	// XYZ: a rect's width axis; W: its half height.
	float4 Right;
	// X: cosine of a spot's outer angle; Y: one over the cosine span to its inner angle; Z: its first shadow tile plus
	// one (asuint), 0 for none; W: the shadow texel's size per metre of distance.
	float4 Cone;
};

// One decal (docs/VisualQualityDesign.md, V8; Renderer/Vulkan/VulkanFrameData.hpp's GpuDecal).
struct RavenDecalData
{
	// World to the decal's unit box (-0.5 to 0.5 on each axis), as three rows of an affine matrix.
	float4 WorldToDecal[3];
	// RGB: linear tint; A: opacity.
	float4 Color;
	// XYZ: the box's center; W: the radius of the sphere around it, for the clusters.
	float4 Bounds;
	// X: the picture's bindless element (asuint), 0 for none; Y: emitted luminance in cd/m².
	float4 Picture;
};

// Where the camera sees a world position from: the camera itself, or for an orthographic camera, whose rays are
// parallel, the point of its plane straight behind the position.
float3 RavenSeenFrom(RavenFrameRecord frame, float3 position)
{
	if (asuint(frame.LocalLights.y) != 0u)
		return frame.CameraPosition.xyz;
	const float3 back = float3(frame.View[0].z, frame.View[1].z, frame.View[2].z);
	return position - (dot(back, position) + frame.View[3].z) * back;
}

// Metres in front of the camera at a reverse-Z depth, for either kind of camera; far for the cleared far plane.
float RavenDepthToMetres(RavenFrameRecord frame, float raw)
{
	const float4 outline = frame.Outline;
	return asuint(frame.LocalLights.y) != 0u ? outline.w / max(raw + outline.z, 1.0e-7) :
		(outline.w - raw) / outline.z;
}

#endif
