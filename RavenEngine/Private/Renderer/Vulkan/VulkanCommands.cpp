#include "Renderer/Vulkan/VulkanCommands.hpp"

#include "Renderer/Vulkan/VulkanShaderModule.hpp"

namespace Raven
{
	void RecordMemoryBarrier(const VulkanDeviceCommands& vk, VkCommandBuffer commands, VkPipelineStageFlags2KHR sourceStages,
		VkAccessFlags2KHR sourceAccess, VkPipelineStageFlags2KHR destinationStages, VkAccessFlags2KHR destinationAccess)
	{
		VkMemoryBarrier2KHR barrier{};
		barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2_KHR;
		barrier.srcStageMask = sourceStages;
		barrier.srcAccessMask = sourceAccess;
		barrier.dstStageMask = destinationStages;
		barrier.dstAccessMask = destinationAccess;
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.memoryBarrierCount = 1;
		dependency.pMemoryBarriers = &barrier;
		vk.PipelineBarrier2(commands, &dependency);
	}

	VkPipeline CreateComputePipeline(const VulkanDevice& device, VkPipelineLayout layout,
		std::span<const std::uint32_t> words, const char* label)
	{
		const VulkanShaderModule module(device, words);
		VkComputePipelineCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		info.stage.module = module.Get();
		info.stage.pName = "CSMain";
		info.layout = layout;
		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateComputePipelines(device.Get(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
		if (result != VK_SUCCESS && pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(device.Get(), pipeline, nullptr);
		CheckCreation(result, pipeline, label);
		return pipeline;
	}
}
