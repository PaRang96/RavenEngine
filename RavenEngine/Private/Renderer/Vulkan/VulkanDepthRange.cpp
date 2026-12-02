#include "Renderer/Vulkan/VulkanDepthRange.hpp"

#include <bit>
#include <cstddef>

namespace Raven
{
	// The reduction's tile per group (DepthRange.comp.hlsl): 16 x 16 threads, each reading 2 x 2 texels. The words
	// start as the smallest depth seen (all bits set) and the largest (zero).
	VulkanDepthRange::VulkanDepthRange(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words)
		: m_Pass(device, physicalDevice, timeline, bindlessLayout, words,
			{ "depth range", { 0xFFFFFFFFu, 0u }, static_cast<std::uint32_t>(sizeof(Constants)), 32 })
	{
	}

	ShaderInterface VulkanDepthRange::GetInterface()
	{
		return VulkanReadbackCompute::GetInterface({ offsetof(Constants, Element), offsetof(Constants, Width),
			offsetof(Constants, Height), offsetof(Constants, Padding) }, { 16, 16, 1 });
	}

	void VulkanDepthRange::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		const Constants& constants) const
	{
		m_Pass.Record(commands, slot, bindless, std::as_bytes(std::span(&constants, 1)), constants.Width, constants.Height);
	}

	std::optional<VulkanDepthRange::Range> VulkanDepthRange::Read(std::size_t slot) const
	{
		const auto words = m_Pass.Take(slot);
		// Word 0 is the smallest drawn depth (the farthest), word 1 the largest (the nearest).
		if (words.size() != 2 || words[0] == 0xFFFFFFFFu || words[1] == 0u)
			return std::nullopt;
		return Range{ std::bit_cast<float>(words[1]), std::bit_cast<float>(words[0]) };
	}
}
