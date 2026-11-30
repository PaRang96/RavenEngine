#include "Renderer/Vulkan/VulkanReadbackCompute.hpp"

#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"

#include <cstring>
#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		void Barrier(const VulkanDeviceCommands& vk, VkCommandBuffer commands, VkPipelineStageFlags2KHR sourceStages,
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

		std::string Label(const char* call, const char* name)
		{
			return std::string(call) + " (" + name + ")";
		}
	}

	struct VulkanReadbackCompute::Pipeline
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Handle = VK_NULL_HANDLE;

		~Pipeline()
		{
			if (Handle != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Handle, nullptr);
		}
	};

	VulkanReadbackCompute::VulkanReadbackCompute(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words,
		Description description)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get()), m_Description(std::move(description))
	{
		if (m_Device == VK_NULL_HANDLE || bindlessLayout == VK_NULL_HANDLE || m_Description.Initial.empty() ||
			m_Description.TileTexels == 0)
			throw std::invalid_argument(std::string("A device, the bindless layout, initial words and a tile are required for ") +
				m_Description.Name);
		try
		{
			VkDescriptorSetLayoutBinding binding{};
			binding.binding = 0;
			binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			binding.descriptorCount = 1;
			binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
			VkDescriptorSetLayoutCreateInfo layoutInfo{};
			layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layoutInfo.bindingCount = 1;
			layoutInfo.pBindings = &binding;
			CheckVulkanResult(vkCreateDescriptorSetLayout(m_Device, &layoutInfo, nullptr, &m_ResultLayout),
				Label("vkCreateDescriptorSetLayout", m_Description.Name).c_str());

			const std::array<VkDescriptorSetLayout, 2> setLayouts{ bindlessLayout, m_ResultLayout };
			const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, m_Description.ConstantBytes };
			VkPipelineLayoutCreateInfo pipelineLayout{};
			pipelineLayout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			pipelineLayout.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size());
			pipelineLayout.pSetLayouts = setLayouts.data();
			pipelineLayout.pushConstantRangeCount = 1;
			pipelineLayout.pPushConstantRanges = &range;
			CheckVulkanResult(vkCreatePipelineLayout(m_Device, &pipelineLayout, nullptr, &m_Layout),
				Label("vkCreatePipelineLayout", m_Description.Name).c_str());

			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FrameSlots };
			VkDescriptorPoolCreateInfo poolInfo{};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.maxSets = FrameSlots;
			poolInfo.poolSizeCount = 1;
			poolInfo.pPoolSizes = &size;
			CheckVulkanResult(vkCreateDescriptorPool(m_Device, &poolInfo, nullptr, &m_Pool),
				Label("vkCreateDescriptorPool", m_Description.Name).c_str());
			std::array<VkDescriptorSetLayout, FrameSlots> layouts{};
			layouts.fill(m_ResultLayout);
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = FrameSlots;
			allocation.pSetLayouts = layouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, m_Sets.data()),
				Label("vkAllocateDescriptorSets", m_Description.Name).c_str());

			const auto bytes = m_Description.Initial.size() * sizeof(std::uint32_t);
			m_Initial = std::make_unique<VulkanBuffer>(device, physicalDevice, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
				VulkanBuffer::Mapping::Persistent);
			std::memcpy(m_Initial->GetMapped(), m_Description.Initial.data(), bytes);
			for (std::size_t slot = 0; slot < FrameSlots; ++slot)
			{
				m_Results[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice, bytes,
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
					VulkanBuffer::Mapping::DeviceLocal);
				m_Readbacks[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice, bytes,
					VK_BUFFER_USAGE_TRANSFER_DST_BIT, VulkanBuffer::Mapping::Persistent);
				const VkDescriptorBufferInfo buffer{ m_Results[slot]->Get(), 0, VK_WHOLE_SIZE };
				VkWriteDescriptorSet write{};
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstSet = m_Sets[slot];
				write.descriptorCount = 1;
				write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				write.pBufferInfo = &buffer;
				vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
			}
			m_Pipeline = CreatePipeline(words);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanReadbackCompute::~VulkanReadbackCompute()
	{
		Destroy();
	}

	void VulkanReadbackCompute::Destroy() noexcept
	{
		m_Pipeline.reset();
		for (auto& result : m_Results)
			result.reset();
		for (auto& readback : m_Readbacks)
			readback.reset();
		m_Initial.reset();
		if (m_Pool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Pool, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
		if (m_ResultLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_ResultLayout, nullptr);
		m_Pool = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
		m_ResultLayout = VK_NULL_HANDLE;
	}

	ShaderInterface VulkanReadbackCompute::GetInterface(std::vector<std::uint32_t> constantOffsets,
		std::array<std::uint32_t, 3> localSize)
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers = { { 1, 0, sizeof(std::uint32_t), {} } };
		using Kind = ShaderImageBinding::Kind;
		result.Images = { { 0, 0, Kind::TextureArray } };
		result.PushConstantOffsets = std::move(constantOffsets);
		result.LocalSize = localSize;
		return result;
	}

	std::shared_ptr<const VulkanReadbackCompute::Pipeline> VulkanReadbackCompute::CreatePipeline(
		std::span<const std::uint32_t> words) const
	{
		const VulkanShaderModule module(m_DeviceOwner, words);
		VkComputePipelineCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		info.stage.module = module.Get();
		info.stage.pName = "CSMain";
		info.layout = m_Layout;
		auto pipeline = std::make_shared<Pipeline>();
		pipeline->Device = m_Device;
		const VkResult result = vkCreateComputePipelines(m_Device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline->Handle);
		if (result != VK_SUCCESS)
			CheckVulkanResult(result, Label("vkCreateComputePipelines", m_Description.Name).c_str());
		return pipeline;
	}

	void VulkanReadbackCompute::ReplacePipeline(std::span<const std::uint32_t> words)
	{
		auto next = CreatePipeline(words);
		m_Timeline.Retire(std::move(m_Pipeline));
		m_Pipeline = std::move(next);
	}

	void VulkanReadbackCompute::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		std::span<const std::byte> constants, std::uint32_t width, std::uint32_t height) const
	{
		if (constants.size() != m_Description.ConstantBytes)
			throw std::invalid_argument(std::string("Push constants do not match the pass: ") + m_Description.Name);
		const auto& vk = m_DeviceOwner.GetCommands();
		const auto buffer = m_Results.at(slot)->Get();
		const VkDeviceSize bytes = m_Description.Initial.size() * sizeof(std::uint32_t);
		const VkBufferCopy reset{ 0, 0, bytes };
		vkCmdCopyBuffer(commands, m_Initial->Get(), buffer, 1, &reset);
		Barrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline->Handle);
		const std::array<VkDescriptorSet, 2> sets{ bindless, m_Sets.at(slot) };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, static_cast<std::uint32_t>(sets.size()),
			sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, static_cast<std::uint32_t>(constants.size()),
			constants.data());
		const auto tile = m_Description.TileTexels;
		vkCmdDispatch(commands, (width + tile - 1) / tile, (height + tile - 1) / tile, 1);
		Barrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR);
		const VkBufferCopy region{ 0, 0, bytes };
		vkCmdCopyBuffer(commands, buffer, m_Readbacks.at(slot)->Get(), 1, &region);
		Barrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR);
		m_Recorded.at(slot) = true;
	}

	std::span<const std::uint32_t> VulkanReadbackCompute::Read(std::size_t slot) const
	{
		if (!m_Recorded.at(slot))
			return {};
		return { reinterpret_cast<const std::uint32_t*>(m_Readbacks.at(slot)->GetMapped()), m_Description.Initial.size() };
	}
}
