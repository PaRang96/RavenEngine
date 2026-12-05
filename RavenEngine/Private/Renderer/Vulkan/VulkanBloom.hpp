#pragma once

#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace Raven
{
	// Bloom (docs/VisualQualityDesign.md, V8, T11): the physically based chain of Jimenez's bloom for Call of Duty:
	// Advanced Warfare (SIGGRAPH 2014). Compute shaders halve the HDR image level by level down to 1/64 of the output,
	// then enlarge each level into the one above it, adding as they go; the output pass mixes the largest level into
	// the image by the camera's bloom strength. One render-graph pass records the whole chain: it writes every level
	// (rgba16f images the graph owns) and orders its own dispatches. Set 0 is the bindless array the levels are read
	// through; set 1 binding 0 is the level written.
	class VulkanBloom
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// The most levels a chain has; the quality tier chooses how many (V10).
		static constexpr std::size_t MaxLevels = RAVEN_BLOOM_LEVELS;
		// Each group covers 8 x 8 texels of the level written.
		static constexpr std::uint32_t GroupTexels = 8;

		// BloomDown.comp.hlsl's and BloomUp.comp.hlsl's push constants.
		struct Constants
		{
			// The image read: its bindless element and the size of one of its texels in UV.
			std::uint32_t Input = 0;
			// The level written.
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			// Downsample only: 1 for the first level, which weighs its taps by brightness.
			std::uint32_t First = 0;
			float InputTexelWidth = 0.0f;
			float InputTexelHeight = 0.0f;
			float Padding[2]{};
		};
		static_assert(sizeof(Constants) == 32);

		// One level as the pass sees it: the bindless element it is read through inside the pass (general layout),
		// and its size.
		struct Level
		{
			std::uint32_t Element = 0;
			VkExtent2D Extent{};
		};

		VulkanBloom(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> downWords, std::span<const std::uint32_t> upWords);
		~VulkanBloom();

		static ShaderInterface GetInterface();
		// Both programs publish together; frames in flight keep the previous pipelines (R3).
		void ReplacePipelines(std::span<const std::uint32_t> downWords, std::span<const std::uint32_t> upWords);

		// After the render graph compiles, and whenever it is rebuilt: the levels each slot's pass writes, at most
		// MaxLevels.
		void BindTargets(std::size_t slot, std::span<const VkImageView> levels);
		// Outside rendering: the whole chain from the HDR image input (its bindless element and size) into levels.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, std::uint32_t input,
			VkExtent2D inputExtent, std::span<const Level> levels) const;

		VulkanBloom(const VulkanBloom&) = delete;
		VulkanBloom& operator=(const VulkanBloom&) = delete;

	private:
		struct Pipelines;
		std::shared_ptr<const Pipelines> CreatePipelines(std::span<const std::uint32_t> downWords,
			std::span<const std::uint32_t> upWords) const;
		void Dispatch(VkCommandBuffer commands, VkDescriptorSet target, const Constants& constants) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_TargetLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		// Per slot, per level: the set that writes the level.
		std::array<std::array<VkDescriptorSet, MaxLevels>, FrameSlots> m_Targets{};
		std::shared_ptr<const Pipelines> m_Pipelines;
	};
}
