#include "Renderer/Vulkan/VulkanBloom.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>

namespace Raven
{
	struct VulkanBloom::Pipelines
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Down = VK_NULL_HANDLE;
		VkPipeline Up = VK_NULL_HANDLE;

		~Pipelines()
		{
			for (const auto pipeline : { Down, Up })
				if (pipeline != VK_NULL_HANDLE)
					vkDestroyPipeline(Device, pipeline, nullptr);
		}
	};

	VulkanBloom::VulkanBloom(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
		std::span<const std::uint32_t> downWords, std::span<const std::uint32_t> upWords)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get())
	{
		try
		{
			const VkDescriptorSetLayoutBinding target{ 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
			VkDescriptorSetLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layout.bindingCount = 1;
			layout.pBindings = &target;
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_TargetLayout), m_TargetLayout,
				"vkCreateDescriptorSetLayout (bloom)");

			const std::array<VkDescriptorSetLayout, 2> sets{ bindlessLayout, m_TargetLayout };
			const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants) };
			VkPipelineLayoutCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
			info.pSetLayouts = sets.data();
			info.pushConstantRangeCount = 1;
			info.pPushConstantRanges = &range;
			CheckCreation(vkCreatePipelineLayout(m_Device, &info, nullptr, &m_Layout), m_Layout, "vkCreatePipelineLayout (bloom)");

			constexpr std::uint32_t SetCount = static_cast<std::uint32_t>(FrameSlots * MaxLevels);
			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SetCount };
			VkDescriptorPoolCreateInfo pool{};
			pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			pool.maxSets = SetCount;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &size;
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_Pool), m_Pool, "vkCreateDescriptorPool (bloom)");
			std::array<VkDescriptorSetLayout, SetCount> layouts{};
			layouts.fill(m_TargetLayout);
			std::array<VkDescriptorSet, SetCount> allocated{};
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = SetCount;
			allocation.pSetLayouts = layouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, allocated.data()), "vkAllocateDescriptorSets (bloom)");
			for (std::size_t slot = 0; slot < FrameSlots; ++slot)
				for (std::size_t level = 0; level < MaxLevels; ++level)
					m_Targets[slot][level] = allocated[slot * MaxLevels + level];
			m_Pipelines = CreatePipelines(downWords, upWords);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanBloom::~VulkanBloom()
	{
		Destroy();
	}

	void VulkanBloom::Destroy() noexcept
	{
		m_Pipelines.reset();
		if (m_Pool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Pool, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
		if (m_TargetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_TargetLayout, nullptr);
		m_Pool = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
		m_TargetLayout = VK_NULL_HANDLE;
	}

	ShaderInterface VulkanBloom::GetInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		using Kind = ShaderImageBinding::Kind;
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 }, { 1, 0, Kind::StorageImage } };
		result.PushConstantOffsets = { offsetof(Constants, Input), offsetof(Constants, Width), offsetof(Constants, Height),
			offsetof(Constants, First), offsetof(Constants, InputTexelWidth), offsetof(Constants, Padding) };
		result.LocalSize = { GroupTexels, GroupTexels, 1 };
		return result;
	}

	std::shared_ptr<const VulkanBloom::Pipelines> VulkanBloom::CreatePipelines(std::span<const std::uint32_t> downWords,
		std::span<const std::uint32_t> upWords) const
	{
		auto pipelines = std::make_shared<Pipelines>();
		pipelines->Device = m_Device;
		pipelines->Down = CreateComputePipeline(m_DeviceOwner, m_Layout, downWords, "vkCreateComputePipelines (bloom downsample)");
		pipelines->Up = CreateComputePipeline(m_DeviceOwner, m_Layout, upWords, "vkCreateComputePipelines (bloom upsample)");
		return pipelines;
	}

	void VulkanBloom::ReplacePipelines(std::span<const std::uint32_t> downWords, std::span<const std::uint32_t> upWords)
	{
		auto next = CreatePipelines(downWords, upWords);
		m_Timeline.Retire(std::move(m_Pipelines));
		m_Pipelines = std::move(next);
	}

	void VulkanBloom::BindTargets(std::size_t slot, std::span<const VkImageView> levels)
	{
		// The slot's previous frame has completed before the graph that owns these images is rebuilt.
		if (levels.empty() || levels.size() > MaxLevels)
			throw std::invalid_argument("Bloom has 1 to " + std::to_string(MaxLevels) + " levels");
		std::array<VkDescriptorImageInfo, MaxLevels> images{};
		std::array<VkWriteDescriptorSet, MaxLevels> writes{};
		for (std::size_t level = 0; level < levels.size(); ++level)
		{
			images[level] = { VK_NULL_HANDLE, levels[level], VK_IMAGE_LAYOUT_GENERAL };
			writes[level].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[level].dstSet = m_Targets.at(slot)[level];
			writes[level].descriptorCount = 1;
			writes[level].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[level].pImageInfo = &images[level];
		}
		vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(levels.size()), writes.data(), 0, nullptr);
	}

	void VulkanBloom::Dispatch(VkCommandBuffer commands, VkDescriptorSet target, const Constants& constants) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 1, 1, &target, 0, nullptr);
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants), &constants);
		vkCmdDispatch(commands, (constants.Width + GroupTexels - 1) / GroupTexels,
			(constants.Height + GroupTexels - 1) / GroupTexels, 1);
	}

	void VulkanBloom::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, std::uint32_t input,
		VkExtent2D inputExtent, std::span<const Level> levels) const
	{
		const auto& vk = m_DeviceOwner.GetCommands();
		const auto& targets = m_Targets.at(slot);
		// Each dispatch reads what the one before it wrote, and the upward passes also write levels the downward
		// passes wrote, so the barrier covers writes too (found by the layer's shader-access analysis, V10 exit check).
		const auto ordered = [&]
		{
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
				VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR | VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR |
					VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR);
		};
		const auto constantsFor = [](std::uint32_t source, VkExtent2D sourceExtent, VkExtent2D written)
		{
			Constants constants;
			constants.Input = source;
			constants.Width = written.width;
			constants.Height = written.height;
			constants.InputTexelWidth = 1.0f / static_cast<float>(sourceExtent.width);
			constants.InputTexelHeight = 1.0f / static_cast<float>(sourceExtent.height);
			return constants;
		};
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, 1, &bindless, 0, nullptr);
		// Down: the scene into the largest level, then each level into the next smaller one.
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Down);
		for (std::size_t level = 0; level < levels.size(); ++level)
		{
			auto constants = level == 0 ? constantsFor(input, inputExtent, levels[0].Extent) :
				constantsFor(levels[level - 1].Element, levels[level - 1].Extent, levels[level].Extent);
			constants.First = level == 0 ? 1u : 0u;
			if (level != 0)
				ordered();
			Dispatch(commands, targets[level], constants);
		}
		// Up: each level gains the smaller one below it, ending in the largest.
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Up);
		for (std::size_t level = levels.size() - 1; level-- > 0;)
		{
			ordered();
			Dispatch(commands, targets[level], constantsFor(levels[level + 1].Element, levels[level + 1].Extent,
				levels[level].Extent));
		}
	}
}
