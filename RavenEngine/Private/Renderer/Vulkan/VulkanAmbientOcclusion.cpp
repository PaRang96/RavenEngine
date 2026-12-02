#include "Renderer/Vulkan/VulkanAmbientOcclusion.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"

#include <cstddef>
#include <stdexcept>

namespace Raven
{
	struct VulkanAmbientOcclusion::Pipelines
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Trace = VK_NULL_HANDLE;
		VkPipeline Blur = VK_NULL_HANDLE;

		~Pipelines()
		{
			if (Trace != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Trace, nullptr);
			if (Blur != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Blur, nullptr);
		}
	};

	VulkanAmbientOcclusion::VulkanAmbientOcclusion(const VulkanDevice& device, VulkanFrameTimeline& timeline,
		VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> traceWords, std::span<const std::uint32_t> blurWords)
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
				"vkCreateDescriptorSetLayout (ambient occlusion)");

			const std::array<VkDescriptorSetLayout, 2> sets{ bindlessLayout, m_TargetLayout };
			const auto createLayout = [&](std::uint32_t constantBytes, VkPipelineLayout& result)
			{
				const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, constantBytes };
				VkPipelineLayoutCreateInfo info{};
				info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
				info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
				info.pSetLayouts = sets.data();
				info.pushConstantRangeCount = 1;
				info.pPushConstantRanges = &range;
				CheckCreation(vkCreatePipelineLayout(m_Device, &info, nullptr, &result), result,
					"vkCreatePipelineLayout (ambient occlusion)");
			};
			createLayout(sizeof(TraceConstants), m_TraceLayout);
			createLayout(sizeof(BlurConstants), m_BlurLayout);

			constexpr std::uint32_t SetCount = static_cast<std::uint32_t>(FrameSlots * 2);
			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, SetCount };
			VkDescriptorPoolCreateInfo pool{};
			pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			pool.maxSets = SetCount;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &size;
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_Pool), m_Pool,
				"vkCreateDescriptorPool (ambient occlusion)");
			std::array<VkDescriptorSetLayout, SetCount> layouts{};
			layouts.fill(m_TargetLayout);
			std::array<VkDescriptorSet, SetCount> allocated{};
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = SetCount;
			allocation.pSetLayouts = layouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, allocated.data()),
				"vkAllocateDescriptorSets (ambient occlusion)");
			for (std::size_t slot = 0; slot < FrameSlots; ++slot)
				m_Targets[slot] = { allocated[slot * 2], allocated[slot * 2 + 1] };
			m_Pipelines = CreatePipelines(traceWords, blurWords);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanAmbientOcclusion::~VulkanAmbientOcclusion()
	{
		Destroy();
	}

	void VulkanAmbientOcclusion::Destroy() noexcept
	{
		m_Pipelines.reset();
		if (m_Pool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Pool, nullptr);
		for (auto* layout : { &m_TraceLayout, &m_BlurLayout })
			if (*layout != VK_NULL_HANDLE)
				vkDestroyPipelineLayout(m_Device, *layout, nullptr);
		if (m_TargetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_TargetLayout, nullptr);
		m_Pool = VK_NULL_HANDLE;
		m_TraceLayout = VK_NULL_HANDLE;
		m_BlurLayout = VK_NULL_HANDLE;
		m_TargetLayout = VK_NULL_HANDLE;
	}

	namespace
	{
		ShaderInterface AmbientInterface(std::vector<std::uint32_t> constantOffsets)
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Compute;
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 1, 0, Kind::StorageImage } };
			result.PushConstantOffsets = std::move(constantOffsets);
			result.LocalSize = { VulkanAmbientOcclusion::GroupTexels, VulkanAmbientOcclusion::GroupTexels, 1 };
			return result;
		}
	}

	ShaderInterface VulkanAmbientOcclusion::GetTraceInterface()
	{
		return AmbientInterface({ offsetof(TraceConstants, Depth), offsetof(TraceConstants, Width),
			offsetof(TraceConstants, Height), offsetof(TraceConstants, Frame), offsetof(TraceConstants, Projection),
			offsetof(TraceConstants, Settings) });
	}

	ShaderInterface VulkanAmbientOcclusion::GetBlurInterface()
	{
		return AmbientInterface({ offsetof(BlurConstants, Input), offsetof(BlurConstants, Width),
			offsetof(BlurConstants, Height), offsetof(BlurConstants, Padding) });
	}

	std::shared_ptr<const VulkanAmbientOcclusion::Pipelines> VulkanAmbientOcclusion::CreatePipelines(
		std::span<const std::uint32_t> traceWords, std::span<const std::uint32_t> blurWords) const
	{
		auto pipelines = std::make_shared<Pipelines>();
		pipelines->Device = m_Device;
		pipelines->Trace = CreateComputePipeline(m_DeviceOwner, m_TraceLayout, traceWords,
			"vkCreateComputePipelines (ambient occlusion)");
		pipelines->Blur = CreateComputePipeline(m_DeviceOwner, m_BlurLayout, blurWords,
			"vkCreateComputePipelines (ambient occlusion blur)");
		return pipelines;
	}

	void VulkanAmbientOcclusion::ReplacePipelines(std::span<const std::uint32_t> traceWords, std::span<const std::uint32_t> blurWords)
	{
		auto next = CreatePipelines(traceWords, blurWords);
		m_Timeline.Retire(std::move(m_Pipelines));
		m_Pipelines = std::move(next);
	}

	void VulkanAmbientOcclusion::BindTargets(std::size_t slot, VkImageView traced, VkImageView blurred)
	{
		// The slot's previous frame has completed before the graph that owns these images is rebuilt.
		const std::array<VkDescriptorImageInfo, 2> images{ {
			{ VK_NULL_HANDLE, traced, VK_IMAGE_LAYOUT_GENERAL },
			{ VK_NULL_HANDLE, blurred, VK_IMAGE_LAYOUT_GENERAL } } };
		std::array<VkWriteDescriptorSet, 2> writes{};
		for (std::size_t index = 0; index < writes.size(); ++index)
		{
			writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[index].dstSet = m_Targets.at(slot)[index];
			writes[index].descriptorCount = 1;
			writes[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			writes[index].pImageInfo = &images[index];
		}
		vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
	}

	void VulkanAmbientOcclusion::Record(VkCommandBuffer commands, VkPipeline pipeline, VkPipelineLayout layout,
		VkDescriptorSet target, VkDescriptorSet bindless, std::span<const std::byte> constants, VkExtent2D extent) const
	{
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
		const std::array<VkDescriptorSet, 2> sets{ bindless, target };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, static_cast<std::uint32_t>(sets.size()),
			sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, static_cast<std::uint32_t>(constants.size()),
			constants.data());
		vkCmdDispatch(commands, (extent.width + GroupTexels - 1) / GroupTexels, (extent.height + GroupTexels - 1) / GroupTexels, 1);
	}

	void VulkanAmbientOcclusion::RecordTrace(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		const TraceConstants& constants, VkExtent2D extent) const
	{
		Record(commands, m_Pipelines->Trace, m_TraceLayout, m_Targets.at(slot)[0], bindless, std::as_bytes(std::span(&constants, 1)), extent);
	}

	void VulkanAmbientOcclusion::RecordBlur(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		const BlurConstants& constants, VkExtent2D extent) const
	{
		Record(commands, m_Pipelines->Blur, m_BlurLayout, m_Targets.at(slot)[1], bindless, std::as_bytes(std::span(&constants, 1)), extent);
	}
}
