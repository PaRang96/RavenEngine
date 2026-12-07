#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"

#include <array>
#include <optional>
#include <stdexcept>
#include <string>

namespace Raven
{
	VkPipelineLayout CreatePipelineLayout(const VulkanDevice& device, std::span<const VkDescriptorSetLayout> sets,
		std::span<const VkPushConstantRange> constants, const char* label)
	{
		VkPipelineLayoutCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
		info.pSetLayouts = sets.data();
		info.pushConstantRangeCount = static_cast<std::uint32_t>(constants.size());
		info.pPushConstantRanges = constants.data();
		VkPipelineLayout layout = VK_NULL_HANDLE;
		CheckCreation(vkCreatePipelineLayout(device.Get(), &info, nullptr, &layout), layout,
			(std::string("vkCreatePipelineLayout (") + label + ")").c_str());
		return layout;
	}

	VkPipeline CreateGraphicsPipeline(const VulkanDevice& device, const GraphicsPipelineDesc& desc)
	{
		const auto fail = [&desc](const char* problem)
		{
			throw std::invalid_argument(std::string(desc.Label) + ": " + problem);
		};
		if (device.Get() == VK_NULL_HANDLE || desc.Layout == VK_NULL_HANDLE || desc.VertexWords.empty())
			fail("a device, a layout and a vertex program are required");
		if (desc.ColorFormats.size() != desc.ColorWrites.size())
			fail("each color attachment needs one write state");
		for (const auto format : desc.ColorFormats)
			if (format == VK_FORMAT_UNDEFINED)
				fail("every color attachment needs a format");
		if ((desc.DepthTest || desc.DepthWrite) && desc.DepthFormat == VK_FORMAT_UNDEFINED)
			fail("depth testing or writing needs a depth attachment");
		if (desc.FragmentWords.empty() && !desc.ColorFormats.empty())
			fail("color attachments need a fragment program");

		const VulkanShaderModule vertex(device, desc.VertexWords);
		std::optional<VulkanShaderModule> fragment;
		if (!desc.FragmentWords.empty())
			fragment.emplace(device, desc.FragmentWords);
		std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vertex.Get();
		stages[0].pName = "VSMain";
		if (fragment)
		{
			stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			stages[1].module = fragment->Get();
			stages[1].pName = "PSMain";
			stages[1].pSpecializationInfo = desc.FragmentSpecialization;
		}

		VkPipelineVertexInputStateCreateInfo vertexInput{};
		vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vertexInput.vertexBindingDescriptionCount = static_cast<std::uint32_t>(desc.Bindings.size());
		vertexInput.pVertexBindingDescriptions = desc.Bindings.data();
		vertexInput.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(desc.Attributes.size());
		vertexInput.pVertexAttributeDescriptions = desc.Attributes.data();
		VkPipelineInputAssemblyStateCreateInfo assembly{};
		assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		assembly.topology = desc.Topology;
		// Restart affects only indexed draws. Metal cannot turn it off for strips, so strips ask for it and
		// draw the same everywhere; lists cannot use it.
		assembly.primitiveRestartEnable = desc.Topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
			desc.Topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ? VK_TRUE : VK_FALSE;
		VkPipelineViewportStateCreateInfo viewport{};
		viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		viewport.viewportCount = 1;
		viewport.scissorCount = 1;
		constexpr std::array<VkDynamicState, 2> dynamicStates{ VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
		VkPipelineDynamicStateCreateInfo dynamic{};
		dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
		dynamic.pDynamicStates = dynamicStates.data();
		VkPipelineRasterizationStateCreateInfo raster{};
		raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		raster.polygonMode = desc.Polygon;
		raster.cullMode = VK_CULL_MODE_NONE;
		raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
		raster.lineWidth = 1.0f;
		raster.depthClampEnable = desc.DepthClamp ? VK_TRUE : VK_FALSE;
		raster.depthBiasEnable = desc.DepthBiasConstant != 0.0f || desc.DepthBiasSlope != 0.0f ? VK_TRUE : VK_FALSE;
		raster.depthBiasConstantFactor = desc.DepthBiasConstant;
		raster.depthBiasSlopeFactor = desc.DepthBiasSlope;
		VkPipelineMultisampleStateCreateInfo multisample{};
		multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineDepthStencilStateCreateInfo depth{};
		depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		depth.depthTestEnable = desc.DepthTest ? VK_TRUE : VK_FALSE;
		depth.depthWriteEnable = desc.DepthWrite ? VK_TRUE : VK_FALSE;
		depth.depthCompareOp = desc.DepthTest ? desc.DepthCompare : VK_COMPARE_OP_ALWAYS;
		VkPipelineColorBlendStateCreateInfo blend{};
		blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		blend.attachmentCount = static_cast<std::uint32_t>(desc.ColorWrites.size());
		blend.pAttachments = desc.ColorWrites.empty() ? nullptr : desc.ColorWrites.data();

		// Dynamic rendering: the pipeline names its attachment formats (docs/RendererDesign.md, R2).
		VkPipelineRenderingCreateInfoKHR rendering{};
		rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
		rendering.colorAttachmentCount = static_cast<std::uint32_t>(desc.ColorFormats.size());
		rendering.pColorAttachmentFormats = desc.ColorFormats.empty() ? nullptr : desc.ColorFormats.data();
		rendering.depthAttachmentFormat = desc.DepthFormat;
		VkGraphicsPipelineCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		info.pNext = &rendering;
		info.stageCount = fragment ? 2u : 1u;
		info.pStages = stages.data();
		info.pVertexInputState = &vertexInput;
		info.pInputAssemblyState = &assembly;
		info.pViewportState = &viewport;
		info.pRasterizationState = &raster;
		info.pMultisampleState = &multisample;
		info.pDepthStencilState = &depth;
		info.pColorBlendState = &blend;
		info.pDynamicState = &dynamic;
		info.layout = desc.Layout;
		info.basePipelineIndex = -1;
		VkPipeline pipeline = VK_NULL_HANDLE;
		const VkResult result = vkCreateGraphicsPipelines(device.Get(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
		// A failed creation can still return a handle; it is destroyed before the throw.
		if (result != VK_SUCCESS && pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(device.Get(), pipeline, nullptr);
		CheckCreation(result, pipeline, (std::string("vkCreateGraphicsPipelines (") + desc.Label + ")").c_str());
		return pipeline;
	}

	void VulkanPipelineHandles::Reset() noexcept
	{
		if (Pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(m_Device, Pipeline, nullptr);
		if (Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, Layout, nullptr);
		Pipeline = VK_NULL_HANDLE;
		Layout = VK_NULL_HANDLE;
	}
}
