#pragma once

#include "Renderer/Vulkan/VulkanReadbackCompute.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace Raven
{
	// The nearest and farthest depth the camera drew, found by reducing the scene's depth image on the GPU
	// and read back once the frame has completed (docs/VisualQualityDesign.md, T8). The sun's cascades are
	// fitted to it, so a high camera spends them on the ground it sees rather than on the air below it.
	class VulkanDepthRange
	{
	public:
		// DepthRange.comp.hlsl's push constants.
		struct Constants
		{
			// The depth image's bindless element and its size in texels.
			std::uint32_t Element = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::uint32_t Padding = 0;
		};

		// Raw reverse-Z depths: Nearest is the largest drawn value, Farthest the smallest above zero, the
		// cleared far plane; Centre the nearest in the 32 x 32 texels at the image's centre, zero where they show only
		// sky (GI's placement, docs/GlobalIlluminationDesign.md, G5b).
		struct Range
		{
			float Nearest = 0.0f;
			float Farthest = 0.0f;
			float Centre = 0.0f;
		};

		VulkanDepthRange(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words);

		static ShaderInterface GetInterface();
		void PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps)
		{
			m_Pass.PreparePipeline(words, swaps);
		}

		// Outside rendering, after the scene pass: reduces the depth image into the slot's result.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const Constants& constants) const;
		// After the slot's previous frame has completed: what that frame drew, or nothing when it drew no
		// depth or recorded no reduction.
		std::optional<Range> Read(std::size_t slot) const;

	private:
		VulkanReadbackCompute m_Pass;
	};
}
