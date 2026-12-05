#include "Renderer/Vulkan/VulkanOverlayPipeline.hpp"

#include "Raven/Renderer/Overlay.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>

namespace Raven
{
	VulkanOverlayPipeline::VulkanOverlayPipeline(const VulkanDevice& device, VkFormat colorFormat,
		VkFormat depthFormat, VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> vertexWords,
		std::span<const std::uint32_t> fragmentWords)
		: m_Handles(device)
	{
		if (bindlessLayout == VK_NULL_HANDLE)
			throw std::invalid_argument("The bindless layout is required for the overlay");
		const VkPushConstantRange screen{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float) * 2 };
		m_Handles.Layout = CreatePipelineLayout(device, std::span(&bindlessLayout, 1), std::span(&screen, 1), "overlay");

		// One OverlayQuad per instance, drawn as a four-vertex strip.
		const VkVertexInputBindingDescription binding{ 0, sizeof(OverlayQuad), VK_VERTEX_INPUT_RATE_INSTANCE };
		const std::array<VkVertexInputAttributeDescription, 7> attributes
		{
			VkVertexInputAttributeDescription{ 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, Rect) },
			VkVertexInputAttributeDescription{ 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, Uv) },
			VkVertexInputAttributeDescription{ 2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, Color) },
			VkVertexInputAttributeDescription{ 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, BorderColor) },
			VkVertexInputAttributeDescription{ 4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, Clip) },
			VkVertexInputAttributeDescription{ 5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(OverlayQuad, CornerRadius) },
			VkVertexInputAttributeDescription{ 6, 0, VK_FORMAT_R32G32_UINT, offsetof(OverlayQuad, Texture) }
		};
		const auto blend = StraightAlphaBlend();
		GraphicsPipelineDesc desc;
		desc.Label = "overlay";
		desc.Layout = m_Handles.Layout;
		desc.VertexWords = vertexWords;
		desc.FragmentWords = fragmentWords;
		desc.Bindings = std::span(&binding, 1);
		desc.Attributes = attributes;
		desc.Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
		// Drawn over everything in submission order; depth is neither tested nor written.
		desc.ColorFormats = std::span(&colorFormat, 1);
		desc.ColorWrites = std::span(&blend, 1);
		desc.DepthFormat = depthFormat;
		m_Handles.Pipeline = CreateGraphicsPipeline(device, desc);
	}

	void VulkanOverlayPipeline::Record(VkCommandBuffer commands, VkDescriptorSet bindless, VkBuffer buffer,
		VkDeviceSize offset, std::uint32_t count, VkExtent2D extent) const
	{
		if (count == 0)
			return;
		const float size[2]{ static_cast<float>(extent.width), static_cast<float>(extent.height) };
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Pipeline);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout, 0, 1, &bindless, 0, nullptr);
		vkCmdPushConstants(commands, m_Handles.Layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(size), size);
		vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
		vkCmdDraw(commands, 4, count, 0, 0);
	}
}
