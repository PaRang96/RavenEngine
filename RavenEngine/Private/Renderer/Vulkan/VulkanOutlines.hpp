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
	// Outlines' edge pass (docs/VisualQualityDesign.md, V8, trimmed in V10): a compute pass that turns the outline image
	// into each pixel's line, one tile at a time in group-shared memory (OutlineEdges.comp.hlsl), and marks which tiles
	// have any; the output pass draws them. The outline image itself is drawn by the lit pipelines' outline mode. Set 0
	// is the bindless array the outline image is read through; set 1 binding 0 is the lines image written and binding 1
	// the tiles image, one texel per tile.
	class VulkanOutlines
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// Each group covers one tile of this many pixels square; the tiles image is the output's size divided by it.
		static constexpr std::uint32_t TileTexels = RAVEN_OUTLINE_TILE;
		// The images the pass writes: lines and tiles.
		static constexpr std::uint32_t TargetCount = 2;

		// OutlineEdges.comp.hlsl's push constants.
		struct Constants
		{
			// The outline image's bindless element.
			std::uint32_t Input = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::uint32_t Padding = 0;
			// The outline image's size; Width and Height are the lines image's.
			std::uint32_t InputWidth = 0;
			std::uint32_t InputHeight = 0;
		};
		static_assert(sizeof(Constants) == 24);

		VulkanOutlines(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> edgesWords);
		~VulkanOutlines();

		static ShaderInterface GetInterface();
		// Frames in flight keep the previous pipeline (R3).
		void ReplacePipeline(std::span<const std::uint32_t> edgesWords);

		// After the render graph compiles, and whenever it is rebuilt: the images each slot's pass writes.
		void BindTargets(std::size_t slot, VkImageView edges, VkImageView tiles);
		// Outside rendering.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const Constants& constants) const;

		VulkanOutlines(const VulkanOutlines&) = delete;
		VulkanOutlines& operator=(const VulkanOutlines&) = delete;

	private:
		struct Pipeline;
		std::shared_ptr<const Pipeline> CreatePipeline(std::span<const std::uint32_t> edgesWords) const;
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
