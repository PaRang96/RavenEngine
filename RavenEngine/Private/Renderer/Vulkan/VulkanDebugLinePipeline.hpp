#pragma once

#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include <cstdint>
#include <span>

namespace Raven
{
	// Developer debug lines (docs/GameServicesDesign.md, FD-32 collider view): DebugLineVertex pairs
	// from the frame's upload ring as a line list, depth-tested against the scene without writing
	// depth, or drawn over it (`onTop`, the joint view). Set 0 is the frame uniform.
	class VulkanDebugLinePipeline
	{
	public:
		// The scene's color and motion targets (docs/VisualQualityDesign.md, V-C); lines leave their motion to
		// the camera.
		VulkanDebugLinePipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat motionFormat, VkFormat depthFormat,
			VkDescriptorSetLayout frameLayout, std::span<const std::uint32_t> vertexWords,
			std::span<const std::uint32_t> fragmentWords, bool onTop);

		// Draws `vertexCount` vertices from `buffer` at `offset`.
		void Record(VkCommandBuffer commands, VkDescriptorSet frame, VkBuffer buffer, VkDeviceSize offset,
			std::uint32_t vertexCount) const;

	private:
		VulkanPipelineHandles m_Handles;
	};
}
