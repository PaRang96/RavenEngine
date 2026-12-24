#pragma once

#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Raven
{

	// A compute pass that reduces a render-graph image to a few words the CPU reads once the frame has completed
	// (docs/VisualQualityDesign.md, T8 and V5): the drawn depth range, the luminance histogram. Set 0 is the
	// bindless array; set 1 binding 0 is the slot's words, reset to their initial values before each dispatch.
	// The words stay in device memory, whose atomics stay on the GPU, and are copied to a mapped buffer at the end.
	class VulkanReadbackCompute
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;

		struct Description
		{
			const char* Name = "";
			// The words each dispatch starts from.
			std::vector<std::uint32_t> Initial;
			std::uint32_t ConstantBytes = 0;
			// Texels of the image one group covers along each axis.
			std::uint32_t TileTexels = 1;
		};

		VulkanReadbackCompute(const VulkanDevice& device, VulkanFrameTimeline& timeline,
			VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words, Description description);
		~VulkanReadbackCompute();

		// The interface a program of such a pass is checked against.
		static ShaderInterface GetInterface(std::vector<std::uint32_t> constantOffsets, std::array<std::uint32_t, 3> localSize);
		// Builds the pipeline and adds its swap; frames in flight keep the previous one (R3).
		void PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps);

		// Outside rendering: reduces an image of this size with these push constants into the slot's words.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, std::span<const std::byte> constants,
			std::uint32_t width, std::uint32_t height) const;
		// After the slot's previous frame has completed: its words, or empty when it recorded no reduction. Taking
		// them clears the slot, so a frame that skipped the pass never returns an older frame's words.
		std::span<const std::uint32_t> Take(std::size_t slot) const;

		VulkanReadbackCompute(const VulkanReadbackCompute&) = delete;
		VulkanReadbackCompute& operator=(const VulkanReadbackCompute&) = delete;

	private:
		struct Pipeline;
		std::shared_ptr<const Pipeline> CreatePipeline(std::span<const std::uint32_t> words) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		Description m_Description;
		VkDescriptorSetLayout m_ResultLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		std::shared_ptr<const Pipeline> m_Pipeline;
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Results;
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Readbacks;
		std::array<VkDescriptorSet, FrameSlots> m_Sets{};
		// The initial words, staged once for the resets.
		std::unique_ptr<VulkanBuffer> m_Initial;
		// Whether the slot's last frame recorded a reduction.
		mutable std::array<bool, FrameSlots> m_Recorded{};
	};
}
