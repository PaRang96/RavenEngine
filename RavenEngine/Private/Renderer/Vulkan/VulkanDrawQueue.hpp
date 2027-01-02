#pragma once

#include "Raven/Renderer/DebugLines.hpp"
#include "Raven/Renderer/Overlay.hpp"
#include "Raven/Renderer/SceneLighting.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "Renderer/Vulkan/VulkanEnvironment.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace Raven
{
	// One frame's CPU-side inputs besides the GPU scene; borrowed spans are used only during the current
	// DrawFrame. Lit meshes and sprites come from the render world (docs/GpuDrivenDesign.md, G7;
	// docs/RenderingContentDesign.md, B0 contract 4).
	struct VulkanDrawQueue
	{
		FrameUniformData Frame{};
		// The sun's shadow cascades, which the frame uniform also carries (docs/VisualQualityDesign.md, T8).
		ShadowCascades Shadows;
		// The camera without this frame's jitter, and whether the frame starts without history: no previous camera, so
		// temporal anti-aliasing (docs/VisualQualityDesign.md, V-C) and GI's reuse of the previous frame start afresh.
		Mat4 UnjitteredViewProjection;
		bool ResetHistory = true;
		// The camera's projection without jitter: ambient occlusion reconstructs view positions from depth with it
		// (docs/VisualQualityDesign.md, V7).
		Mat4 Projection;
		// The sky (docs/VisualQualityDesign.md, V4); none while a photograph is still loading, when the sky lights
		// every surface evenly instead.
		std::optional<VulkanEnvironment::Inputs> Environment;
		// The sun's illuminance at the ground and its angular radius, for the computed sky's disc.
		float SunIlluminance = 0.0f;
		// The camera's look (docs/VisualQualityDesign.md, V5).
		SceneLook Look;
		// The player's sharpening after temporal anti-aliasing, 0 to 1; 0 without it (V10).
		float Sharpening = 0.0f;
		// The scene's local lights, borrowed for the frame (V6).
		std::span<const LocalLight> LocalLights;
		// The scene's decals, borrowed for the frame (V8).
		std::span<const Decal> Decals;
		// Developer lines, borrowed for the frame (FD-32 collider view).
		std::span<const DebugLineVertex> DebugLines;
		// Drawn after DebugLines, over the scene's depth.
		std::span<const DebugLineVertex> DebugLinesOnTop;
		// Screen-space 2D quads drawn last (docs/UIDesign.md, section 4), borrowed for the frame.
		std::span<const OverlayQuad> Overlay;
		// Texture regions written before drawing, such as new glyphs; pixels borrowed for the frame.
		struct TextureUpload
		{
			VkImage Image = VK_NULL_HANDLE;
			std::uint32_t X = 0;
			std::uint32_t Y = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::span<const std::byte> Pixels;
		};
		std::vector<TextureUpload> Uploads;
	};

	// The camera's motion for temporal anti-aliasing (docs/VisualQualityDesign.md, V-C).
	struct VulkanTemporalView
	{
		// The previous frame's view-projection without jitter; empty starts without history.
		std::optional<Mat4> Previous;
		// This frame's sub-pixel offset, in pixels within [-0.5, 0.5].
		float JitterX = 0.0f;
		float JitterY = 0.0f;
		std::uint32_t Width = 1;
		std::uint32_t Height = 1;
	};

	// The frame uniform: camera, lighting, the sun's shadow cascades, the camera's motion and the renderer's
	// clock. The renderer's Upload completes the per-slot fields (bindless elements, the debug view, the fitted
	// cluster slices).
	void BuildVulkanDrawQueue(VulkanDrawQueue& queue, const Mat4& view, const Mat4& projection,
		const SceneLighting& lighting = {}, const ShadowSettings& shadows = {}, bool depthClamp = false,
		std::optional<ShadowSpan> span = std::nullopt, const VulkanTemporalView& temporal = {}, float seconds = 0.0f,
		float delta = 0.0f);
}
