#include "Renderer/Vulkan/VulkanFullscreenPipeline.hpp"

#include <array>
#include <stdexcept>
#include <string>

namespace Raven
{
	VulkanFullscreenPipeline::VulkanFullscreenPipeline(const VulkanDevice& device, VkFormat outputFormat,
		VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> vertexWords,
		std::span<const std::uint32_t> fragmentWords, std::uint32_t constantBytes, const char* name, const SceneTargets& scene)
		: m_ConstantBytes(constantBytes), m_ReadsFrame(scene.Frame != VK_NULL_HANDLE), m_Handles(device)
	{
		if (bindlessLayout == VK_NULL_HANDLE)
			throw std::invalid_argument(std::string("The bindless layout is required for ") + name);
		const std::array<VkDescriptorSetLayout, 2> sets{ bindlessLayout, scene.Frame };
		const VkPushConstantRange constants{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, constantBytes };
		m_Handles.Layout = CreatePipelineLayout(device, std::span(sets).first(m_ReadsFrame ? 2 : 1),
			std::span(&constants, 1), name);

		// The triangle comes from the vertex index; there is no vertex input. Motion, inside the scene pass, takes
		// two channels.
		const std::array<VkFormat, 2> formats{ outputFormat, scene.Motion };
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ WriteColor(),
			WriteColor(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT) };
		const std::size_t colors = scene.Motion != VK_FORMAT_UNDEFINED ? 2 : 1;
		GraphicsPipelineDesc desc;
		desc.Label = name;
		desc.Layout = m_Handles.Layout;
		desc.VertexWords = vertexWords;
		desc.FragmentWords = fragmentWords;
		desc.ColorFormats = std::span(formats).first(colors);
		desc.ColorWrites = std::span(writes).first(colors);
		desc.DepthFormat = scene.Depth;
		// The triangle lies at the far plane, depth 0 in reverse-Z (T5), where the scene's depth was cleared.
		desc.DepthTest = scene.Depth != VK_FORMAT_UNDEFINED;
		desc.DepthCompare = VK_COMPARE_OP_EQUAL;
		m_Handles.Pipeline = CreateGraphicsPipeline(device, desc);
	}

	void VulkanFullscreenPipeline::Record(VkCommandBuffer commands, VkDescriptorSet bindless,
		std::span<const std::byte> constants, VkDescriptorSet frame) const
	{
		if (constants.size() != m_ConstantBytes)
			throw std::invalid_argument("Full-screen pass constants do not match the pipeline");
		if ((frame != VK_NULL_HANDLE) != m_ReadsFrame)
			throw std::invalid_argument("A full-screen pass binds the frame set exactly when its pipeline reads it");
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Pipeline);
		const std::array<VkDescriptorSet, 2> sets{ bindless, frame };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout, 0, m_ReadsFrame ? 2u : 1u,
			sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, m_Handles.Layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, m_ConstantBytes, constants.data());
		vkCmdDraw(commands, 3, 1, 0, 0);
	}
}
