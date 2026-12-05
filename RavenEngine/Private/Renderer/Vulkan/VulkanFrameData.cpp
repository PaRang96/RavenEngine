#include "Renderer/Vulkan/VulkanFrameData.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace Raven
{
	VulkanFrameLayout::VulkanFrameLayout(const VulkanDevice& device)
		: m_Device(device.Get())
	{
		// Binding 0 is the frame uniform; 1 to 4 are the local lights, their clusters and their shadow matrices
		// (docs/VisualQualityDesign.md, V6), which the cluster pass writes and lit shaders read; 5 the decals (V8).
		constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
			VK_SHADER_STAGE_COMPUTE_BIT;
		const std::array<VkDescriptorSetLayoutBinding, 6> bindings{ {
			{ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stages, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr },
			{ 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr },
			{ 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr },
			// The local lights' shadow matrices (V6b).
			{ 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr },
			// The decals (V8).
			{ 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr } } };
		VkDescriptorSetLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		info.bindingCount = static_cast<std::uint32_t>(bindings.size());
		info.pBindings = bindings.data();
		const VkResult result = vkCreateDescriptorSetLayout(m_Device, &info, nullptr, &m_Layout);
		if (result != VK_SUCCESS)
		{
			m_Layout = VK_NULL_HANDLE;
			throw std::runtime_error("vkCreateDescriptorSetLayout (frame) failed: " + std::to_string(result));
		}
	}

	VulkanFrameLayout::~VulkanFrameLayout()
	{
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_Layout, nullptr);
	}

	bool VulkanUploadRing::Begin(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDeviceSize required)
	{
		m_Offset = 0;
		if (m_Buffer && m_Buffer->GetSize() >= required)
			return false;
		// Grow geometrically and keep the size across frames, so steady scenes never reallocate.
		constexpr VkDeviceSize maxBytes = std::numeric_limits<VkDeviceSize>::max();
		VkDeviceSize capacity = m_Buffer ? m_Buffer->GetSize() : 64 * 1024;
		while (capacity < required)
			capacity = capacity <= maxBytes / 2 ? capacity * 2 : required;
		auto replacement = std::make_shared<VulkanBuffer>(device, capacity, Usage,
			VulkanBuffer::Mapping::Persistent);
		timeline.Retire(std::move(m_Buffer));
		m_Buffer = std::move(replacement);
		return true;
	}

	VkDeviceSize VulkanUploadRing::Push(std::span<const std::byte> bytes)
	{
		const VkDeviceSize offset = Align(m_Offset);
		if (!m_Buffer || offset > m_Buffer->GetSize() || bytes.size() > m_Buffer->GetSize() - offset)
			throw std::length_error("Upload ring allocation exceeds the frame's reserved size");
		if (!bytes.empty())
			std::memcpy(m_Buffer->GetMapped() + offset, bytes.data(), bytes.size());
		m_Offset = offset + bytes.size();
		return offset;
	}
}
