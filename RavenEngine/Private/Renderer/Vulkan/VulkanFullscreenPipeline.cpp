#include "Renderer/Vulkan/VulkanFullscreenPipeline.hpp"

#include "Renderer/Vulkan/VulkanShaderModule.hpp"

#include <array>
#include <stdexcept>
#include <string>

namespace Raven
{
	VulkanFullscreenPipeline::VulkanFullscreenPipeline(const VulkanDevice& device, VkFormat outputFormat,
		VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> vertexWords,
		std::span<const std::uint32_t> fragmentWords, std::uint32_t constantBytes, const char* name, const SceneTargets& scene)
		: m_Device(device.Get()), m_ConstantBytes(constantBytes)
	{
		if (m_Device == VK_NULL_HANDLE || outputFormat == VK_FORMAT_UNDEFINED || bindlessLayout == VK_NULL_HANDLE)
			throw std::invalid_argument(std::string("A device, an output format and the bindless layout are required for ") + name);
		try
		{
			const VulkanShaderModule vertex(device, vertexWords);
			const VulkanShaderModule fragment(device, fragmentWords);
			std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
			stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
			stages[0].module = vertex.Get();
			stages[0].pName = "VSMain";
			stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			stages[1].module = fragment.Get();
			stages[1].pName = "PSMain";

			// The triangle comes from the vertex index; there is no vertex input.
			VkPipelineVertexInputStateCreateInfo vertexInput{};
			vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			VkPipelineInputAssemblyStateCreateInfo assembly{};
			assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
			assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
			VkPipelineViewportStateCreateInfo viewport{};
			viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
			viewport.viewportCount = 1;
			viewport.scissorCount = 1;
			const std::array<VkDynamicState, 2> dynamicStates{ VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
			VkPipelineDynamicStateCreateInfo dynamic{};
			dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
			dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
			dynamic.pDynamicStates = dynamicStates.data();
			VkPipelineRasterizationStateCreateInfo raster{};
			raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
			raster.polygonMode = VK_POLYGON_MODE_FILL;
			raster.cullMode = VK_CULL_MODE_NONE;
			raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
			raster.lineWidth = 1.0f;
			VkPipelineMultisampleStateCreateInfo multisample{};
			multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
			multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
			VkPipelineDepthStencilStateCreateInfo depth{};
			depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
			if (scene.Depth != VK_FORMAT_UNDEFINED)
			{
				// The triangle lies at the far plane, depth 0 in reverse-Z (T5), where the scene's depth was cleared.
				depth.depthTestEnable = VK_TRUE;
				depth.depthCompareOp = VK_COMPARE_OP_EQUAL;
			}
			VkPipelineColorBlendAttachmentState color{};
			color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
				VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
			VkPipelineColorBlendAttachmentState motion{};
			motion.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
			const std::array<VkPipelineColorBlendAttachmentState, 2> attachments{ color, motion };
			const std::array<VkFormat, 2> formats{ outputFormat, scene.Motion };
			const std::uint32_t colorCount = scene.Motion != VK_FORMAT_UNDEFINED ? 2u : 1u;
			VkPipelineColorBlendStateCreateInfo blend{};
			blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
			blend.attachmentCount = colorCount;
			blend.pAttachments = attachments.data();

			const VkPushConstantRange constants{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, constantBytes };
			VkPipelineLayoutCreateInfo layoutInfo{};
			layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			const std::array<VkDescriptorSetLayout, 2> setLayouts{ bindlessLayout, scene.Frame };
			m_ReadsFrame = scene.Frame != VK_NULL_HANDLE;
			layoutInfo.setLayoutCount = m_ReadsFrame ? 2u : 1u;
			layoutInfo.pSetLayouts = setLayouts.data();
			layoutInfo.pushConstantRangeCount = 1;
			layoutInfo.pPushConstantRanges = &constants;
			VkPipelineLayout layout = VK_NULL_HANDLE;
			CheckVulkanResult(vkCreatePipelineLayout(m_Device, &layoutInfo, nullptr, &layout),
				(std::string("vkCreatePipelineLayout (") + name + ")").c_str());
			m_Layout = layout;

			VkPipelineRenderingCreateInfoKHR rendering{};
			rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
			rendering.colorAttachmentCount = colorCount;
			rendering.pColorAttachmentFormats = formats.data();
			rendering.depthAttachmentFormat = scene.Depth;
			VkGraphicsPipelineCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
			info.pNext = &rendering;
			info.stageCount = static_cast<std::uint32_t>(stages.size());
			info.pStages = stages.data();
			info.pVertexInputState = &vertexInput;
			info.pInputAssemblyState = &assembly;
			info.pViewportState = &viewport;
			info.pRasterizationState = &raster;
			info.pMultisampleState = &multisample;
			info.pDepthStencilState = &depth;
			info.pColorBlendState = &blend;
			info.pDynamicState = &dynamic;
			info.layout = m_Layout;
			info.basePipelineIndex = -1;
			VkPipeline pipeline = VK_NULL_HANDLE;
			CheckVulkanResult(vkCreateGraphicsPipelines(m_Device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
				(std::string("vkCreateGraphicsPipelines (") + name + ")").c_str());
			m_Pipeline = pipeline;
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanFullscreenPipeline::~VulkanFullscreenPipeline()
	{
		Destroy();
	}

	void VulkanFullscreenPipeline::Record(VkCommandBuffer commands, VkDescriptorSet bindless,
		std::span<const std::byte> constants, VkDescriptorSet frame) const
	{
		if (constants.size() != m_ConstantBytes)
			throw std::invalid_argument("Full-screen pass constants do not match the pipeline");
		if ((frame != VK_NULL_HANDLE) != m_ReadsFrame)
			throw std::invalid_argument("A full-screen pass binds the frame set exactly when its pipeline reads it");
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Pipeline);
		const std::array<VkDescriptorSet, 2> sets{ bindless, frame };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Layout, 0, m_ReadsFrame ? 2u : 1u, sets.data(),
			0, nullptr);
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, m_ConstantBytes, constants.data());
		vkCmdDraw(commands, 3, 1, 0, 0);
	}

	void VulkanFullscreenPipeline::Destroy() noexcept
	{
		if (m_Pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(m_Device, m_Pipeline, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
		m_Pipeline = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
	}
}
