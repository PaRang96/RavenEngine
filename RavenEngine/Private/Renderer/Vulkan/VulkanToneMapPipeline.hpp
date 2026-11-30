#pragma once

#include "Raven/Math/Transform.hpp"
#include "Renderer/Vulkan/VulkanFullscreenPipeline.hpp"

#include <cstdint>
#include <span>

namespace Raven
{
	// The output pass's first draw (docs/VisualQualityDesign.md, T4): one full-screen triangle that reads
	// the scene's HDR image through the bindless array and writes display colors to the swapchain image.
	// Set 0 is the bindless array; the push constants name the HDR element and whether the swapchain
	// format needs the shader to encode sRGB itself.
	class VulkanToneMapPipeline
	{
	public:
		// ToneMap.frag.hlsl's push constants (docs/VisualQualityDesign.md, V5).
		struct Constants
		{
			std::uint32_t Input = 0;
			std::uint32_t EncodeSrgb = 0;
			// 0 AgX, 1 Neutral, 2 ACES.
			std::uint32_t Curve = 0;
			// The grading table's bindless element, 0 for none.
			std::uint32_t Table = 0;
			// RGB: white-balance gains; W: contrast.
			Vec4 Balance{ 1.0f, 1.0f, 1.0f, 1.0f };
			float Saturation = 1.0f;
			float Padding[3]{};
		};

		VulkanToneMapPipeline(const VulkanDevice& device, VkFormat outputFormat, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> vertexWords, std::span<const std::uint32_t> fragmentWords)
			: m_Pipeline(device, outputFormat, bindlessLayout, vertexWords, fragmentWords, sizeof(Constants), "tone map")
		{
		}

		void Record(VkCommandBuffer commands, VkDescriptorSet bindless, const Constants& constants) const
		{
			m_Pipeline.Record(commands, bindless, std::as_bytes(std::span(&constants, 1)));
		}

	private:
		VulkanFullscreenPipeline m_Pipeline;
	};
}
