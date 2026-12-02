#pragma once

#include "Renderer/Vulkan/VulkanDevice.hpp"

#include <cstdint>
#include <span>
#include <vector>

// The Vulkan helpers every renderer class shares (docs/CodingRules.md, rule 1): barriers, compute pipelines,
// creation checks and enumeration. A new pass uses these instead of writing its own.
namespace Raven
{
	// One global memory barrier: everything the source stages wrote with sourceAccess becomes visible to the
	// destination stages' destinationAccess.
	void RecordMemoryBarrier(const VulkanDeviceCommands& vk, VkCommandBuffer commands, VkPipelineStageFlags2KHR sourceStages,
		VkAccessFlags2KHR sourceAccess, VkPipelineStageFlags2KHR destinationStages, VkAccessFlags2KHR destinationAccess);

	// A compute pipeline running words' CSMain with layout. A failed creation destroys any partial handle and
	// throws, naming label.
	VkPipeline CreateComputePipeline(const VulkanDevice& device, VkPipelineLayout layout,
		std::span<const std::uint32_t> words, const char* label);

	// Throws for a failed creation, first clearing the output handle, which failed creation does not
	// guarantee to leave usable.
	template<typename Handle>
	void CheckCreation(VkResult result, Handle& handle, const char* operation)
	{
		if (result != VK_SUCCESS)
			handle = VK_NULL_HANDLE;
		CheckVulkanResult(result, operation);
	}

	// Every value of a Vulkan count-then-fill query, called as query(&count, data), asking again while the
	// list grows between the two calls (VK_INCOMPLETE).
	template<typename Value, typename Query>
	std::vector<Value> EnumerateVulkan(Query query, const char* operation)
	{
		std::vector<Value> values;
		VkResult result = VK_SUCCESS;
		do
		{
			std::uint32_t count = 0;
			CheckVulkanResult(query(&count, nullptr), operation);
			values.resize(count);
			if (count == 0)
				return values;
			result = query(&count, values.data());
			if (result != VK_INCOMPLETE)
				CheckVulkanResult(result, operation);
			values.resize(count);
		}
		while (result == VK_INCOMPLETE);
		return values;
	}
}
