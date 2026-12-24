#include "Renderer/Vulkan/VulkanOutlines.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"

#include <cstddef>

namespace Raven
{
	struct VulkanOutlines::Pipeline
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Edges = VK_NULL_HANDLE;

		~Pipeline()
		{
			if (Edges != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Edges, nullptr);
		}
	};

	VulkanOutlines::VulkanOutlines(const VulkanDevice& device, VulkanFrameTimeline& timeline,
		VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> edgesWords)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get())
	{
		try
		{
			// The lines image, then the tiles image.
			const std::array<VkDescriptorSetLayoutBinding, TargetCount> targets
			{
				VkDescriptorSetLayoutBinding{ 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				VkDescriptorSetLayoutBinding{ 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }
			};
			VkDescriptorSetLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layout.bindingCount = TargetCount;
			layout.pBindings = targets.data();
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_TargetLayout), m_TargetLayout,
				"vkCreateDescriptorSetLayout (outlines)");

			const std::array<VkDescriptorSetLayout, 2> sets{ bindlessLayout, m_TargetLayout };
			const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants) };
			VkPipelineLayoutCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
			info.pSetLayouts = sets.data();
			info.pushConstantRangeCount = 1;
			info.pPushConstantRanges = &range;
			CheckCreation(vkCreatePipelineLayout(m_Device, &info, nullptr, &m_Layout), m_Layout,
				"vkCreatePipelineLayout (outlines)");

			constexpr auto SetCount = static_cast<std::uint32_t>(FrameSlots);
			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SetCount * TargetCount };
			VkDescriptorPoolCreateInfo pool{};
			pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			pool.maxSets = SetCount;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &size;
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_Pool), m_Pool, "vkCreateDescriptorPool (outlines)");
			std::array<VkDescriptorSetLayout, FrameSlots> layouts{};
			layouts.fill(m_TargetLayout);
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = SetCount;
			allocation.pSetLayouts = layouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, m_Targets.data()),
				"vkAllocateDescriptorSets (outlines)");
			m_Pipeline = CreatePipeline(edgesWords);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanOutlines::~VulkanOutlines()
	{
		Destroy();
	}

	void VulkanOutlines::Destroy() noexcept
	{
		m_Pipeline.reset();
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

	ShaderInterface VulkanOutlines::GetInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		using Kind = ShaderImageBinding::Kind;
		// The edge and tile images are rgba8 (VulkanFrameRenderer's OutlineFormat, V10 step 2).
		constexpr auto rgba8 = ShaderImageBinding::Format::Rgba8;
		result.Images = { { 0, 0, Kind::TextureArray }, { 1, 0, Kind::StorageImage, 1, rgba8 },
			{ 1, 1, Kind::StorageImage, 1, rgba8 } };
		result.PushConstantOffsets = { offsetof(Constants, Input), offsetof(Constants, Width), offsetof(Constants, Height),
			offsetof(Constants, Padding), offsetof(Constants, InputWidth), offsetof(Constants, InputHeight) };
		result.LocalSize = { TileTexels, TileTexels, 1 };
		return result;
	}

	std::shared_ptr<const VulkanOutlines::Pipeline> VulkanOutlines::CreatePipeline(std::span<const std::uint32_t> edgesWords) const
	{
		auto pipeline = std::make_shared<Pipeline>();
		pipeline->Device = m_Device;
		pipeline->Edges = CreateComputePipeline(m_DeviceOwner, m_Layout, edgesWords, "vkCreateComputePipelines (outline edges)");
		return pipeline;
	}

	void VulkanOutlines::ReplacePipeline(std::span<const std::uint32_t> edgesWords)
	{
		auto next = CreatePipeline(edgesWords);
		m_Timeline.Retire(std::move(m_Pipeline));
		m_Pipeline = std::move(next);
	}

	void VulkanOutlines::BindTargets(std::size_t slot, VkImageView edges, VkImageView tiles)
	{
		// The slot's previous frame has completed before the graph that owns the images is rebuilt.
		const std::array<VkDescriptorImageInfo, TargetCount> images
		{
			VkDescriptorImageInfo{ VK_NULL_HANDLE, edges, VK_IMAGE_LAYOUT_GENERAL },
			VkDescriptorImageInfo{ VK_NULL_HANDLE, tiles, VK_IMAGE_LAYOUT_GENERAL }
		};
		std::array<VkWriteDescriptorSet, TargetCount> writes{};
		for (std::uint32_t binding = 0; binding < TargetCount; ++binding)
		{
			writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[binding].dstSet = m_Targets.at(slot);
			writes[binding].dstBinding = binding;
			writes[binding].descriptorCount = 1;
			writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[binding].pImageInfo = &images[binding];
		}
		vkUpdateDescriptorSets(m_Device, TargetCount, writes.data(), 0, nullptr);
	}

	void VulkanOutlines::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		const Constants& constants) const
	{
		const std::array<VkDescriptorSet, 2> sets{ bindless, m_Targets.at(slot) };
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline->Edges);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, static_cast<std::uint32_t>(sets.size()),
			sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants), &constants);
		// One group per tile, so every texel of the tiles image is written.
		vkCmdDispatch(commands, (constants.Width + TileTexels - 1) / TileTexels, (constants.Height + TileTexels - 1) / TileTexels, 1);
	}
}
