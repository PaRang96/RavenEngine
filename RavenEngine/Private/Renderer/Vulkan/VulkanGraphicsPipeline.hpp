#pragma once

#include "Renderer/Vulkan/VulkanDevice.hpp"

#include <cstdint>
#include <span>

// Graphics-pipeline creation shared by every renderer pipeline class (docs/CodingRules.md, rule 1): the classes
// name what differs in a GraphicsPipelineDesc, and the fixed state (one viewport and scissor, set dynamically, one
// sample, dynamic rendering) lives only here.
namespace Raven
{
	inline constexpr VkColorComponentFlags AllColorComponents = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
		VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

	// An attachment written as the fragment program returns it, in the given channels; none leaves it untouched.
	constexpr VkPipelineColorBlendAttachmentState WriteColor(VkColorComponentFlags channels = AllColorComponents) noexcept
	{
		VkPipelineColorBlendAttachmentState state{};
		state.colorWriteMask = channels;
		return state;
	}

	// Straight alpha over what is below: blended sprites and the overlay.
	constexpr VkPipelineColorBlendAttachmentState StraightAlphaBlend() noexcept
	{
		VkPipelineColorBlendAttachmentState state = WriteColor();
		state.blendEnable = VK_TRUE;
		state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		state.colorBlendOp = VK_BLEND_OP_ADD;
		state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		state.alphaBlendOp = VK_BLEND_OP_ADD;
		return state;
	}

	// Adds to what is below, every channel at full weight: the overdraw view's counts (docs/VisualQualityDesign.md, T14).
	constexpr VkPipelineColorBlendAttachmentState AdditiveBlend() noexcept
	{
		VkPipelineColorBlendAttachmentState state = WriteColor();
		state.blendEnable = VK_TRUE;
		state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
		state.colorBlendOp = VK_BLEND_OP_ADD;
		state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		state.alphaBlendOp = VK_BLEND_OP_ADD;
		return state;
	}

	// Each field names one choice; the defaults draw filled triangles with no vertex input and no depth.
	struct GraphicsPipelineDesc
	{
		// Names the pipeline in error messages.
		const char* Label = "graphics pipeline";
		VkPipelineLayout Layout = VK_NULL_HANDLE;
		// VSMain and PSMain; no fragment words make a depth-only pipeline.
		std::span<const std::uint32_t> VertexWords;
		std::span<const std::uint32_t> FragmentWords;
		const VkSpecializationInfo* FragmentSpecialization = nullptr;
		std::span<const VkVertexInputBindingDescription> Bindings;
		std::span<const VkVertexInputAttributeDescription> Attributes;
		VkPrimitiveTopology Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPolygonMode Polygon = VK_POLYGON_MODE_FILL;
		// Applied when either factor is nonzero. Depth is reverse-Z (docs/VisualQualityDesign.md, T5): a positive bias
		// moves fragments toward the camera.
		float DepthBiasConstant = 0.0f;
		float DepthBiasSlope = 0.0f;
		bool DepthClamp = false;
		// One write state per color attachment.
		std::span<const VkFormat> ColorFormats;
		std::span<const VkPipelineColorBlendAttachmentState> ColorWrites;
		// A pass may attach depth without testing it; testing or writing needs a depth format.
		VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
		bool DepthTest = false;
		bool DepthWrite = false;
		VkCompareOp DepthCompare = VK_COMPARE_OP_GREATER;
	};

	// A pipeline layout over sets and push ranges; throws naming label.
	VkPipelineLayout CreatePipelineLayout(const VulkanDevice& device, std::span<const VkDescriptorSetLayout> sets,
		std::span<const VkPushConstantRange> constants, const char* label);

	// Throws std::invalid_argument for a description that cannot form a pipeline, and the Vulkan error for a failed
	// creation, each naming the label; nothing is left to destroy after a throw.
	VkPipeline CreateGraphicsPipeline(const VulkanDevice& device, const GraphicsPipelineDesc& desc);

	// A pipeline with the layout it was made with, destroyed together.
	class VulkanPipelineHandles
	{
	public:
		VulkanPipelineHandles() = default;
		explicit VulkanPipelineHandles(const VulkanDevice& device) noexcept : m_Device(device.Get()) {}
		~VulkanPipelineHandles() { Reset(); }

		VulkanPipelineHandles(const VulkanPipelineHandles&) = delete;
		VulkanPipelineHandles& operator=(const VulkanPipelineHandles&) = delete;

		VkPipelineLayout Layout = VK_NULL_HANDLE;
		VkPipeline Pipeline = VK_NULL_HANDLE;

	private:
		void Reset() noexcept;

		VkDevice m_Device = VK_NULL_HANDLE;
	};
}
