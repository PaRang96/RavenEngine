#pragma once

#include "Renderer/Vulkan/VulkanDevice.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace Raven
{
	// One full-screen triangle that reads render-graph images through the bindless array (set 0) and writes
	// one color attachment, with its inputs in fragment push constants: the tone map (docs/VisualQualityDesign.md,
	// T4) and temporal anti-aliasing (V-C).
	class VulkanFullscreenPipeline
	{
	public:
		// Inside the scene pass (the sky, docs/VisualQualityDesign.md, V4): a second color target for motion, and
		// the scene's depth, which the triangle tests at the far plane, so it fills only what nothing covers.
		struct SceneTargets
		{
			VkFormat Motion = VK_FORMAT_UNDEFINED;
			VkFormat Depth = VK_FORMAT_UNDEFINED;
			// The frame uniform's set, bound at set 1, for a pass that reads the frame (the sky's fog, V7).
			VkDescriptorSetLayout Frame = VK_NULL_HANDLE;
		};

		VulkanFullscreenPipeline(const VulkanDevice& device, VkFormat outputFormat, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> vertexWords, std::span<const std::uint32_t> fragmentWords,
			std::uint32_t constantBytes, const char* name, const SceneTargets& scene = {});
		~VulkanFullscreenPipeline();

		// constants holds exactly the pipeline's constant bytes; frame is the frame set exactly when the pipeline
		// was made with a frame layout.
		void Record(VkCommandBuffer commands, VkDescriptorSet bindless, std::span<const std::byte> constants,
			VkDescriptorSet frame = VK_NULL_HANDLE) const;

		VulkanFullscreenPipeline(const VulkanFullscreenPipeline&) = delete;
		VulkanFullscreenPipeline& operator=(const VulkanFullscreenPipeline&) = delete;

	private:
		void Destroy() noexcept;

		VkDevice m_Device = VK_NULL_HANDLE;
		std::uint32_t m_ConstantBytes = 0;
		bool m_ReadsFrame = false;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkPipeline m_Pipeline = VK_NULL_HANDLE;
	};
}
