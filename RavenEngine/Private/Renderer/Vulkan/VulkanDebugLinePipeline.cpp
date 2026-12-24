#include "Renderer/Vulkan/VulkanDebugLinePipeline.hpp"

#include "Raven/Renderer/DebugLines.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>

namespace Raven
{
	VulkanDebugLinePipeline::VulkanDebugLinePipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat motionFormat,
		VkFormat depthFormat, VkDescriptorSetLayout frameLayout, std::span<const std::uint32_t> vertexWords,
		std::span<const std::uint32_t> fragmentWords, bool onTop)
		: m_Handles(device)
	{
		if (frameLayout == VK_NULL_HANDLE)
			throw std::invalid_argument("The frame layout is required for debug lines");
		m_Handles.Layout = CreatePipelineLayout(device, std::span(&frameLayout, 1), {}, "debug lines");

		const VkVertexInputBindingDescription binding{ 0, sizeof(DebugLineVertex), VK_VERTEX_INPUT_RATE_VERTEX };
		const std::array<VkVertexInputAttributeDescription, 2> attributes
		{
			VkVertexInputAttributeDescription{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(DebugLineVertex, Position) },
			VkVertexInputAttributeDescription{ 1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(DebugLineVertex, Color) }
		};
		// Lines write the camera-motion marker (DebugLine.frag.hlsl), so the temporal pass moves them with the camera.
		const std::array<VkFormat, 2> formats{ colorFormat, motionFormat };
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ WriteColor(),
			WriteColor(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT) };
		GraphicsPipelineDesc desc;
		desc.Label = onTop ? "debug lines on top" : "debug lines";
		desc.Layout = m_Handles.Layout;
		desc.VertexWords = vertexWords;
		desc.FragmentWords = fragmentWords;
		desc.Bindings = std::span(&binding, 1);
		desc.Attributes = attributes;
		desc.Topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
		desc.ColorFormats = formats;
		desc.ColorWrites = writes;
		// Lines on a visible surface pass the depth test, since the vertex program pulls them toward the camera
		// (DebugLine.vert.hlsl); hidden lines do not. Depth is left as the scene wrote it; reverse-Z (T5) makes
		// nearer fragments greater. Lines on top skip the test and show through every surface.
		desc.DepthFormat = depthFormat;
		desc.DepthTest = !onTop;
		desc.DepthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL;
		m_Handles.Pipeline = CreateGraphicsPipeline(device, desc);
	}

	void VulkanDebugLinePipeline::Record(VkCommandBuffer commands, VkDescriptorSet frame, VkBuffer buffer,
		VkDeviceSize offset, std::uint32_t vertexCount) const
	{
		if (vertexCount < 2)
			return;
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Pipeline);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout, 0, 1, &frame, 0, nullptr);
		vkCmdBindVertexBuffers(commands, 0, 1, &buffer, &offset);
		vkCmdDraw(commands, vertexCount & ~1u, 1, 0, 0);
	}
}
