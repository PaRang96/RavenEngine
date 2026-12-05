#pragma once

#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace Raven
{
	// Outlines' spreading step (docs/VisualQualityDesign.md, V8): a compute pass that finds, for each pixel, the nearest
	// outlined pixel in its row (OutlineRows.comp.hlsl); the output pass then looks along its column. The outline image
	// itself is drawn by the lit pipelines' outline mode. Set 0 is the bindless array the outline image is read
	// through; set 1 binding 0 is the image written.
	class VulkanOutlines
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// Each group covers 8 x 8 pixels.
		static constexpr std::uint32_t GroupTexels = 8;

		// OutlineRows.comp.hlsl's push constants.
		struct Constants
		{
			// The outline image's bindless element.
			std::uint32_t Input = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::uint32_t Padding = 0;
		};
		static_assert(sizeof(Constants) == 16);

		VulkanOutlines(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> rowsWords);
		~VulkanOutlines();

		static ShaderInterface GetInterface();
		// Frames in flight keep the previous pipeline (R3).
		void ReplacePipeline(std::span<const std::uint32_t> rowsWords);

		// After the render graph compiles, and whenever it is rebuilt: the image each slot's pass writes.
		void BindTarget(std::size_t slot, VkImageView rows);
		// Outside rendering.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const Constants& constants) const;

		VulkanOutlines(const VulkanOutlines&) = delete;
		VulkanOutlines& operator=(const VulkanOutlines&) = delete;

	private:
		struct Pipeline;
		std::shared_ptr<const Pipeline> CreatePipeline(std::span<const std::uint32_t> rowsWords) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_TargetLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		std::array<VkDescriptorSet, FrameSlots> m_Targets{};
		std::shared_ptr<const Pipeline> m_Pipeline;
	};
}
