#pragma once

#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace Raven
{
	// Inside the scene pass (the sky, docs/VisualQualityDesign.md, V4): a second color target for motion, and
	// the scene's depth, which the triangle tests at the far plane, so it fills only what nothing covers.
	// Declared outside the class so its member initializers are complete where the constructor's default
	// argument uses them; Clang rejects that use inside the enclosing class.
	struct VulkanFullscreenSceneTargets
	{
		VkFormat Motion = VK_FORMAT_UNDEFINED;
		VkFormat Depth = VK_FORMAT_UNDEFINED;
		// The frame uniform's set, bound at set 1, for a pass that reads the frame (the sky's fog, V7).
		VkDescriptorSetLayout Frame = VK_NULL_HANDLE;
	};

	// One full-screen triangle that reads images through the bindless array (set 0) and writes one color attachment,
	// with its inputs in fragment push constants. Its users: the tone map (docs/VisualQualityDesign.md, T4), temporal
	// anti-aliasing and the three SMAA passes (V-C), the sky (V4), the environment's atmosphere, prefilter,
	// irradiance and lookup-table passes (T9).
	class VulkanFullscreenPipeline
	{
	public:
		using SceneTargets = VulkanFullscreenSceneTargets;

		VulkanFullscreenPipeline(const VulkanDevice& device, VkFormat outputFormat, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> vertexWords, std::span<const std::uint32_t> fragmentWords,
			std::uint32_t constantBytes, const char* name, const SceneTargets& scene = {});

		// constants holds exactly the pipeline's constant bytes; frame is the frame set exactly when the pipeline
		// was made with a frame layout.
		void Record(VkCommandBuffer commands, VkDescriptorSet bindless, std::span<const std::byte> constants,
			VkDescriptorSet frame = VK_NULL_HANDLE) const;
		// The same for one constants struct, the fragment program's push-constant block.
		template<typename Constants>
			requires (!std::is_same_v<Constants, std::span<const std::byte>> && std::is_trivially_copyable_v<Constants>)
		void Record(VkCommandBuffer commands, VkDescriptorSet bindless, const Constants& constants,
			VkDescriptorSet frame = VK_NULL_HANDLE) const
		{
			Record(commands, bindless, std::as_bytes(std::span(&constants, 1)), frame);
		}

	private:
		std::uint32_t m_ConstantBytes = 0;
		bool m_ReadsFrame = false;
		VulkanPipelineHandles m_Handles;
	};
}
