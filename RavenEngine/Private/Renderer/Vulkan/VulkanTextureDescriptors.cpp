#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"

#include "Raven/Core/Log.hpp"

#include "Renderer/Vulkan/VulkanTexture.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <string>

namespace Raven
{
	namespace
	{
		void CheckDescriptorResult(VkResult result, const char* operation)
		{
			if (result != VK_SUCCESS)
				throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(result));
		}
	}

	VulkanTextureDescriptors::VulkanTextureDescriptors(const VulkanDevice& device, float maxAnisotropy)
		: m_Device(device.Get())
	{
		if (m_Device == VK_NULL_HANDLE)
			throw std::invalid_argument("Texture descriptors require a device");

		try
		{
			// Elements change only after the frames that used them retire, so updates never
			// touch a descriptor a pending frame reads (update-after-bind, unused while pending).
			const std::array<VkDescriptorSetLayoutBinding, 2> bindless
			{
				// Vertex programs see them too: a material's vertex offset may sample a texture (B0
				// contract 2), and Material.hlsli declares them in every lit program.
				VkDescriptorSetLayoutBinding{ 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
					BindlessCapacity,
					// Compute reads render-graph images, such as the depth range (docs/VisualQualityDesign.md, T8).
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				VkDescriptorSetLayoutBinding{ 1, VK_DESCRIPTOR_TYPE_SAMPLER,
					static_cast<std::uint32_t>(SamplerCount), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr }
			};
			const std::array<VkDescriptorBindingFlags, 2> flags
			{
				VkDescriptorBindingFlags{ VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
					VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT },
				VkDescriptorBindingFlags{ 0 }
			};
			VkDescriptorSetLayoutBindingFlagsCreateInfo flagInfo{};
			flagInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
			flagInfo.bindingCount = static_cast<std::uint32_t>(flags.size());
			flagInfo.pBindingFlags = flags.data();
			VkDescriptorSetLayoutCreateInfo bindlessInfo{};
			bindlessInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			bindlessInfo.pNext = &flagInfo;
			bindlessInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
			bindlessInfo.bindingCount = static_cast<std::uint32_t>(bindless.size());
			bindlessInfo.pBindings = bindless.data();
			CheckDescriptorResult(vkCreateDescriptorSetLayout(m_Device, &bindlessInfo, nullptr, &m_BindlessLayout),
				"vkCreateDescriptorSetLayout (bindless textures)");

			const std::array<VkDescriptorPoolSize, 2> sizes
			{
				VkDescriptorPoolSize{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, BindlessCapacity },
				VkDescriptorPoolSize{ VK_DESCRIPTOR_TYPE_SAMPLER, static_cast<std::uint32_t>(SamplerCount) }
			};
			VkDescriptorPoolCreateInfo poolInfo{};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
			poolInfo.maxSets = 1;
			poolInfo.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
			poolInfo.pPoolSizes = sizes.data();
			CheckDescriptorResult(vkCreateDescriptorPool(m_Device, &poolInfo, nullptr, &m_BindlessPool),
				"vkCreateDescriptorPool (bindless textures)");
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_BindlessPool;
			allocation.descriptorSetCount = 1;
			allocation.pSetLayouts = &m_BindlessLayout;
			CheckDescriptorResult(vkAllocateDescriptorSets(m_Device, &allocation, &m_BindlessSet),
				"vkAllocateDescriptorSets (bindless textures)");

			// The fixed sampler set (FD-21): linear, blending between mip levels, so textures with a
			// mip chain stay smooth in the distance, and anisotropic where the device allows, so surfaces
			// seen at a grazing angle stay sharp (T13). Element 0 clamps at the edges, element 1 repeats;
			// a material picks one per texture slot.
			std::array<VkDescriptorImageInfo, SamplerCount> samplers{};
			for (std::size_t index = 0; index < SamplerCount; ++index)
			{
				const auto address = index == 0 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
				VkSamplerCreateInfo samplerInfo{};
				samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
				samplerInfo.magFilter = VK_FILTER_LINEAR;
				samplerInfo.minFilter = VK_FILTER_LINEAR;
				samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
				samplerInfo.addressModeU = address;
				samplerInfo.addressModeV = address;
				samplerInfo.addressModeW = address;
				samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
				if (maxAnisotropy > 1.0f)
				{
					samplerInfo.anisotropyEnable = VK_TRUE;
					samplerInfo.maxAnisotropy = maxAnisotropy;
				}
				CheckDescriptorResult(vkCreateSampler(m_Device, &samplerInfo, nullptr, &m_Samplers[index]),
					"vkCreateSampler (bindless textures)");
				samplers[index] = { m_Samplers[index], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
			}
			VkWriteDescriptorSet write{};
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = m_BindlessSet;
			write.dstBinding = 1;
			write.descriptorCount = static_cast<std::uint32_t>(SamplerCount);
			write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			write.pImageInfo = samplers.data();
			vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	void VulkanTextureDescriptors::CreateBinding(VulkanTexture& texture, TextureUse use)
	{
		if (texture.GetDevice() != m_Device || texture.GetView() == VK_NULL_HANDLE)
			throw std::invalid_argument("Texture descriptors require a texture from the same device");
		// The first texture is the context's white, element 0.
		if (m_WhiteView == VK_NULL_HANDLE)
		{
			m_WhiteView = texture.GetView();
			texture.SetBindlessIndex(0);
			WriteElement(0, texture);
			return;
		}
		const auto element = AllocateElement(use);
		texture.SetBindlessIndex(element);
		if (element != 0)
			WriteElement(element, texture);
	}

	std::uint32_t VulkanTextureDescriptors::AllocateElement(TextureUse use)
	{
		auto& elements = m_Classes[use == TextureUse::Engine ? 0 : 1];
		std::uint32_t element = 0;
		if (!elements.Free.empty())
		{
			element = elements.Free.back();
			elements.Free.pop_back();
		}
		else if (elements.Next < elements.End)
			element = elements.Next++;
		if (element == 0)
		{
			// Full: the texture samples white, one line per fill (FD-06, a data error, not fatal).
			if (!std::exchange(elements.ReportedFull, true))
				Log(LogLevel::Warning, std::format("The bindless {} textures are full ({} elements); further textures draw "
					"white until some are released", use == TextureUse::Engine ? "engine" : "content", elements.End - elements.First));
			return 0;
		}
		++elements.Used;
		return element;
	}

	std::uint32_t VulkanTextureDescriptors::BindView(VkImageView view, VkImageLayout layout)
	{
		if (view == VK_NULL_HANDLE)
			throw std::invalid_argument("A render-graph image needs a view to bind");
		const auto element = AllocateElement(TextureUse::Engine);
		if (element != 0)
			WriteView(element, view, layout);
		return element;
	}

	void VulkanTextureDescriptors::ReleaseBinding(const VulkanTexture& texture) noexcept
	{
		ReleaseElement(texture.GetBindlessIndex());
	}

	void VulkanTextureDescriptors::ReleaseElement(std::uint32_t element) noexcept
	{
		for (auto& elements : m_Classes)
			if (element >= elements.First && element < elements.End)
			{
				// Freed elements sample white until reused, so a stale index never shows another
				// texture (AA2-RND-05 step 1).
				if (m_WhiteView != VK_NULL_HANDLE)
				{
					const VkDescriptorImageInfo image{ VK_NULL_HANDLE, m_WhiteView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
					VkWriteDescriptorSet write{};
					write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					write.dstSet = m_BindlessSet;
					write.dstBinding = 0;
					write.dstArrayElement = element;
					write.descriptorCount = 1;
					write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					write.pImageInfo = &image;
					vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
				}
				try
				{
					elements.Free.push_back(element);
					--elements.Used;
					elements.ReportedFull = false;
				}
				catch (...)
				{
					// The element stays unused until shutdown.
				}
			}
	}

	void VulkanTextureDescriptors::WriteBinding(const VulkanTexture& target, const VulkanTexture& contents) const noexcept
	{
		// A texture created while its class was full shares element 0 and must not overwrite white.
		if (target.GetBindlessIndex() != 0 || target.GetView() == m_WhiteView)
			WriteElement(target.GetBindlessIndex(), contents);
	}

	void VulkanTextureDescriptors::WriteElement(std::uint32_t element, const VulkanTexture& contents) const noexcept
	{
		WriteView(element, contents.GetView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	}

	void VulkanTextureDescriptors::WriteView(std::uint32_t element, VkImageView view, VkImageLayout layout) const noexcept
	{
		const VkDescriptorImageInfo image{ VK_NULL_HANDLE, view, layout };
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_BindlessSet;
		write.dstBinding = 0;
		write.dstArrayElement = element;
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		write.pImageInfo = &image;
		vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
	}

	VulkanTextureDescriptors::~VulkanTextureDescriptors()
	{
		Destroy();
	}

	void VulkanTextureDescriptors::Destroy() noexcept
	{
		for (auto& sampler : m_Samplers)
		{
			if (sampler != VK_NULL_HANDLE)
				vkDestroySampler(m_Device, sampler, nullptr);
			sampler = VK_NULL_HANDLE;
		}
		if (m_BindlessPool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_BindlessPool, nullptr);
		m_BindlessPool = VK_NULL_HANDLE;
		if (m_BindlessLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_BindlessLayout, nullptr);
		m_BindlessLayout = VK_NULL_HANDLE;
	}
}
