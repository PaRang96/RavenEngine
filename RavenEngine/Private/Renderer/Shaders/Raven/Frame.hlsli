// The frame uniform at set 1 binding 0 (docs/RendererDesign.md, R4), written once per frame. It
// mirrors FrameUniformData in Renderer/Vulkan/VulkanFrameData.hpp; every shader that reads it
// declares it through this file, because the interface check compares its whole layout.
#ifndef RAVEN_FRAME_HLSLI
#define RAVEN_FRAME_HLSLI

struct FrameData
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
	// The previous frame's view-projection without jitter, for motion vectors (docs/VisualQualityDesign.md,
	// V-C).
	float4 PreviousViewProjection[4];
	// X, Y: this frame's sub-pixel jitter in clip space, included in ViewProjection; Z, W: one over the
	// render size in pixels.
	float4 Jitter;
	// The sky's light (docs/VisualQualityDesign.md, V4), asuint: X the reflection map's bindless element, Y the
	// diffuse map's, Z the split-sum table's, W the reflection map's level count. X zero: the sky lights every
	// surface evenly with SkyLuminance.
	float4 Environment;
};

#endif
