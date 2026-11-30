#include "Renderer/Vulkan/VulkanColorPipeline.hpp"

#include "Renderer/Vulkan/VulkanShaderModule.hpp"
#include "Raven/Renderer/ColorVertex.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace Raven
{
	VulkanColorPipeline::VulkanColorPipeline(const VulkanDevice& device,
		VkFormat colorFormat, VkFormat motionFormat, VkFormat depthFormat, VkDescriptorSetLayout textureLayout,
		VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout, std::span<const std::uint32_t> vertexWords,
		std::span<const std::uint32_t> fragmentWords, std::span<const ShaderStageVariable> vertexInputs, Mode mode,
		bool cutout, bool depthClamp)
		: m_Device(device.Get())
	{
		// Shadow and Depth pipelines have no color attachment.
		const bool shadow = mode == Mode::Shadow || mode == Mode::Depth;
		if (m_Device == VK_NULL_HANDLE || (colorFormat == VK_FORMAT_UNDEFINED) != shadow ||
			depthFormat == VK_FORMAT_UNDEFINED || textureLayout == VK_NULL_HANDLE || frameLayout == VK_NULL_HANDLE ||
			sceneLayout == VK_NULL_HANDLE || (fragmentWords.empty() && !shadow))
			throw std::runtime_error("A device, attachment formats and set layouts are required for the color pipeline");

		try
		{
			const VulkanShaderModule vertex(device, vertexWords);
			std::optional<VulkanShaderModule> fragment;
			if (!fragmentWords.empty())
				fragment.emplace(device, fragmentWords);

			std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
			stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
			stages[0].module = vertex.Get();
			stages[0].pName = "VSMain";
			stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			stages[1].module = fragment ? fragment->Get() : VK_NULL_HANDLE;
			stages[1].pName = "PSMain";
			// Fragment specialization constant 0 turns on the sprite cut-out discard (Sprite.frag.hlsl).
			const VkBool32 cutoutValue = cutout ? VK_TRUE : VK_FALSE;
			const VkSpecializationMapEntry cutoutEntry{ 0, 0, sizeof(VkBool32) };
			const VkSpecializationInfo specialization{ 1, &cutoutEntry, sizeof(VkBool32), &cutoutValue };
			if (cutout)
				stages[1].pSpecializationInfo = &specialization;

			const std::array<VkVertexInputBindingDescription, 1> bindings
			{
				VkVertexInputBindingDescription{ 0, sizeof(ColorVertex), VK_VERTEX_INPUT_RATE_VERTEX }
			};
			// ColorVertex's attributes by location (Color.vert.hlsl's VertexInput).
			constexpr std::array<VkVertexInputAttributeDescription, 5> vertexLayout
			{
				VkVertexInputAttributeDescription{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Position) },
				VkVertexInputAttributeDescription{ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Color) },
				VkVertexInputAttributeDescription{ 2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Normal) },
				VkVertexInputAttributeDescription{ 3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ColorVertex, UV) },
				VkVertexInputAttributeDescription{ 4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ColorVertex, Tangent) }
			};
			std::vector<VkVertexInputAttributeDescription> attributes;
			for (const auto& input : vertexInputs)
			{
				if (input.Location >= vertexLayout.size())
					throw std::invalid_argument("A color pipeline's vertex program reads location " +
						std::to_string(input.Location) + ", which ColorVertex does not have");
				attributes.push_back(vertexLayout[input.Location]);
			}
			VkPipelineVertexInputStateCreateInfo vertexInput{};
			vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
			vertexInput.vertexBindingDescriptionCount = static_cast<std::uint32_t>(bindings.size());
			vertexInput.pVertexBindingDescriptions = bindings.data();
			vertexInput.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
			vertexInput.pVertexAttributeDescriptions = attributes.data();
			VkPipelineInputAssemblyStateCreateInfo assembly{};
			assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
			assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

			VkPipelineViewportStateCreateInfo viewport{};
			viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
			viewport.viewportCount = 1;
			viewport.scissorCount = 1;
			const std::array<VkDynamicState, 2> dynamicStates{ VK_DYNAMIC_STATE_VIEWPORT,
				VK_DYNAMIC_STATE_SCISSOR };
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
			if (mode == Mode::Shadow)
			{
				// Casters move away from the sun (reverse-Z: toward depth 0) by a slope-scaled amount, so lit
				// surfaces at a grazing angle do not shadow themselves; the receiver's normal offset does the
				// rest. Clamping keeps casters nearer the sun than the cascade at its near plane.
				raster.depthBiasEnable = VK_TRUE;
				raster.depthBiasConstantFactor = -1.0f;
				raster.depthBiasSlopeFactor = -1.5f;
				raster.depthClampEnable = depthClamp ? VK_TRUE : VK_FALSE;
			}
			if (mode == Mode::Lines)
			{
				// Depth bias applies to polygons rasterized as lines; it pulls edges in front of the
				// filled surface they came from, so they pass the depth test without z-fighting. Depth
				// is reverse-Z (T5), so nearer is larger.
				raster.polygonMode = VK_POLYGON_MODE_LINE;
				raster.depthBiasEnable = VK_TRUE;
				raster.depthBiasConstantFactor = 1.0f;
				raster.depthBiasSlopeFactor = 1.0f;
			}
			VkPipelineMultisampleStateCreateInfo multisample{};
			multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
			multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
			VkPipelineDepthStencilStateCreateInfo depth{};
			depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
			depth.depthTestEnable = VK_TRUE;
			depth.depthWriteEnable = mode == Mode::Fill || shadow ? VK_TRUE : VK_FALSE;
			// Reverse-Z (T5): nearer fragments have greater depth. A prepassed surface matches the depth its own
			// vertex program wrote.
			depth.depthCompareOp = mode == Mode::Lines ? VK_COMPARE_OP_GREATER_OR_EQUAL :
				mode == Mode::Prepassed ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_GREATER;

			VkPipelineColorBlendAttachmentState color{};
			color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
				VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
			if (mode == Mode::Blend)
			{
				color.blendEnable = VK_TRUE;
				color.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				color.colorBlendOp = VK_BLEND_OP_ADD;
				color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				color.alphaBlendOp = VK_BLEND_OP_ADD;
			}
			// Motion is written only by surfaces that own the pixel.
			VkPipelineColorBlendAttachmentState motion{};
			if (mode == Mode::Fill || mode == Mode::Prepassed)
				motion.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
			const std::array<VkPipelineColorBlendAttachmentState, 2> attachments{ color, motion };
			const std::array<VkFormat, 2> formats{ colorFormat, motionFormat };
			const std::uint32_t colorCount = shadow ? 0u : motionFormat != VK_FORMAT_UNDEFINED ? 2u : 1u;
			VkPipelineColorBlendStateCreateInfo blend{};
			blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
			blend.attachmentCount = colorCount;
			blend.pAttachments = colorCount != 0 ? attachments.data() : nullptr;

			VkPipelineLayoutCreateInfo layoutInfo{};
			layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			const std::array<VkDescriptorSetLayout, 3> setLayouts{ textureLayout, frameLayout, sceneLayout };
			layoutInfo.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size());
			layoutInfo.pSetLayouts = setLayouts.data();
			// Every lit layout is the same, so sets and the view index stay bound across pipelines.
			const VkPushConstantRange viewRange{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(std::uint32_t) };
			layoutInfo.pushConstantRangeCount = 1;
			layoutInfo.pPushConstantRanges = &viewRange;
			VkPipelineLayout layout = VK_NULL_HANDLE;
			VkResult result = vkCreatePipelineLayout(m_Device, &layoutInfo, nullptr, &layout);
			if (result != VK_SUCCESS)
				throw std::runtime_error("vkCreatePipelineLayout failed: " + std::to_string(result));
			m_Layout = layout;

			// Dynamic rendering: the pipeline names its attachment formats (R2).
			VkPipelineRenderingCreateInfoKHR rendering{};
			rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
			rendering.colorAttachmentCount = colorCount;
			rendering.pColorAttachmentFormats = colorCount != 0 ? formats.data() : nullptr;
			rendering.depthAttachmentFormat = depthFormat;

			VkGraphicsPipelineCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
			info.pNext = &rendering;
			info.stageCount = fragment ? static_cast<std::uint32_t>(stages.size()) : 1;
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
			info.renderPass = VK_NULL_HANDLE;
			info.subpass = 0;
			info.basePipelineIndex = -1;
			// Pipeline creation can return a valid output even when the call fails.
			// Keep that output owned so the failure path also destroys it.
			result = vkCreateGraphicsPipelines(m_Device, VK_NULL_HANDLE, 1, &info,
				nullptr, &m_Pipeline);
			if (result != VK_SUCCESS)
				throw std::runtime_error("vkCreateGraphicsPipelines failed: " + std::to_string(result));
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	void VulkanColorPipeline::Bind(VkCommandBuffer commands,
		VkDescriptorSet texture) const
	{
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Pipeline);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Layout,
			0, 1, &texture, 0, nullptr);
	}

	void VulkanColorPipeline::BindFrame(VkCommandBuffer commands, VkDescriptorSet frame) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Layout,
			1, 1, &frame, 0, nullptr);
	}

	void VulkanColorPipeline::BindScene(VkCommandBuffer commands, VkDescriptorSet scene) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Layout,
			2, 1, &scene, 0, nullptr);
	}

	void VulkanColorPipeline::PushView(VkCommandBuffer commands, std::uint32_t view) const
	{
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(view), &view);
	}

	VulkanColorPipeline::~VulkanColorPipeline()
	{
		Destroy();
	}

	void VulkanColorPipeline::Destroy() noexcept
	{
		if (m_Pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(m_Device, m_Pipeline, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
	}
}
