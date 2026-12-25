#include "Renderer/Vulkan/VulkanColorPipeline.hpp"

#include "Raven/Renderer/ColorVertex.hpp"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace Raven
{
	namespace
	{
		using Mode = VulkanColorPipeline::Mode;

		// What each mode fixes; the constructor's arguments supply only formats, layouts and programs.
		struct ModeState
		{
			Mode Value;
			// Whether the pipeline has the scene's color (and, when given, motion) attachments.
			bool Color;
			bool WritesMotion;
			bool Blends;
			VkPolygonMode Polygon;
			float BiasConstant;
			float BiasSlope;
			bool DepthTest;
			bool DepthWrite;
			VkCompareOp DepthCompare;
		};

		// Reverse-Z (docs/VisualQualityDesign.md, T5): nearer fragments have greater depth, and a positive bias moves
		// toward the camera.
		constexpr std::array<ModeState, 8> ModeStates
		{ {
			// Opaque surfaces, which own their pixel and its motion.
			{ Mode::Fill, true, true, false, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, true, true, VK_COMPARE_OP_GREATER },
			// Triangle edges pulled in front of the filled surface they came from, so they pass the depth test
			// without z-fighting.
			{ Mode::Lines, true, false, false, VK_POLYGON_MODE_LINE, 1.0f, 1.0f, true, false, VK_COMPARE_OP_GREATER_OR_EQUAL },
			// Straight alpha over the scene, tested without writing depth; the surface below keeps the motion.
			{ Mode::Blend, true, false, true, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, true, false, VK_COMPARE_OP_GREATER },
			// Casters moved away from the light (toward depth 0) by a slope-scaled amount, so lit surfaces at a
			// grazing angle do not shadow themselves; the receiver's normal offset does the rest.
			{ Mode::Shadow, false, false, false, VK_POLYGON_MODE_FILL, -1.0f, -1.5f, true, true, VK_COMPARE_OP_GREATER },
			{ Mode::Depth, false, false, false, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, true, true, VK_COMPARE_OP_GREATER },
			// Shades only the surface whose depth its own vertex program wrote in the prepass.
			{ Mode::Prepassed, true, true, false, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, true, false, VK_COMPARE_OP_EQUAL },
			// The nearest outlined surface owns its pixel of the outline image (V8).
			{ Mode::Outline, true, false, false, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, true, true, VK_COMPARE_OP_GREATER },
			// Every fragment of every view along the three axes writes its voxel; nothing is attached to test.
			{ Mode::Voxelize, false, false, false, VK_POLYGON_MODE_FILL, 0.0f, 0.0f, false, false, VK_COMPARE_OP_ALWAYS },
		} };

		consteval bool ModeStatesInOrder()
		{
			for (std::size_t index = 0; index < ModeStates.size(); ++index)
				if (static_cast<std::size_t>(ModeStates[index].Value) != index)
					return false;
			return true;
		}
		static_assert(ModeStatesInOrder(), "ModeStates lists every mode in declaration order");

		// ColorVertex's attributes by location (Color.vert.hlsl's VertexInput).
		constexpr std::array<VkVertexInputAttributeDescription, 5> ColorVertexLayout
		{
			VkVertexInputAttributeDescription{ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Position) },
			VkVertexInputAttributeDescription{ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Color) },
			VkVertexInputAttributeDescription{ 2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ColorVertex, Normal) },
			VkVertexInputAttributeDescription{ 3, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ColorVertex, UV) },
			VkVertexInputAttributeDescription{ 4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ColorVertex, Tangent) }
		};
	}

	VulkanColorPipeline::VulkanColorPipeline(const VulkanDevice& device, const Desc& desc)
		: m_Handles(device)
	{
		const auto& state = ModeStates[static_cast<std::size_t>(desc.PipelineMode)];
		if ((desc.ColorFormat != VK_FORMAT_UNDEFINED) != state.Color || desc.TextureLayout == VK_NULL_HANDLE ||
			desc.FrameLayout == VK_NULL_HANDLE || desc.SceneLayout == VK_NULL_HANDLE ||
			(desc.FragmentWords.empty() && state.Color))
			throw std::invalid_argument("A color pipeline needs the set layouts, and a color format and fragment program "
				"exactly when its mode draws color");
		const bool voxelize = desc.PipelineMode == Mode::Voxelize;
		if (voxelize != (desc.VoxelLayout != VK_NULL_HANDLE) || (voxelize && (desc.FragmentWords.empty() ||
			desc.DepthFormat != VK_FORMAT_UNDEFINED)) || desc.VertexConstantBytes < sizeof(std::uint32_t) ||
			(!voxelize && desc.VertexConstantBytes != sizeof(std::uint32_t)))
			throw std::invalid_argument("A voxelize pipeline, and only one, needs the voxel set and a fragment program, has "
				"no depth, and may push more than the view index");

		// Every lit layout is the same, so sets and the view index stay bound across pipelines.
		const std::array<VkDescriptorSetLayout, 4> sets{ desc.TextureLayout, desc.FrameLayout, desc.SceneLayout,
			desc.VoxelLayout };
		const VkPushConstantRange view{ VK_SHADER_STAGE_VERTEX_BIT, 0, desc.VertexConstantBytes };
		m_Handles.Layout = CreatePipelineLayout(device, std::span(sets).first(voxelize ? 4 : 3), std::span(&view, 1),
			"color");

		// Fragment specialization constant 0 turns on the cut-out discard, in sprites (Sprite.frag.hlsl) and lit
		// materials (Raven/Material.hlsli) alike; constant 1 turns on the overdraw count, in the engine's sprite and
		// shaded programs (Sprite.frag.hlsl, Color.frag.hlsl); constant 2 tells lit materials their alpha blends, so it
		// stays their opacity rather than their roughness (Raven/Material.hlsli, GI G5); constants 3 and 4, set unless
		// the description clears them, let lit materials read GI's images and the debug view (G8).
		const std::array<VkBool32, 5> constants{ desc.Cutout ? VK_TRUE : VK_FALSE, desc.Overdraw ? VK_TRUE : VK_FALSE,
			state.Blends ? VK_TRUE : VK_FALSE, desc.GlobalIllumination ? VK_TRUE : VK_FALSE,
			desc.DebugViews ? VK_TRUE : VK_FALSE };
		std::array<VkSpecializationMapEntry, constants.size()> entries{};
		for (std::uint32_t index = 0; index < entries.size(); ++index)
			entries[index] = { index, index * static_cast<std::uint32_t>(sizeof(VkBool32)), sizeof(VkBool32) };
		const VkSpecializationInfo specialization{ static_cast<std::uint32_t>(entries.size()), entries.data(),
			sizeof(constants), constants.data() };
		const bool specialized = desc.Cutout || desc.Overdraw || state.Blends || !desc.GlobalIllumination ||
			!desc.DebugViews;
		const VkVertexInputBindingDescription binding{ 0, sizeof(ColorVertex), VK_VERTEX_INPUT_RATE_VERTEX };
		// Only the attributes the vertex program reads are declared, so none goes unconsumed.
		std::vector<VkVertexInputAttributeDescription> attributes;
		for (const auto& input : desc.VertexInputs)
		{
			if (input.Location >= ColorVertexLayout.size())
				throw std::invalid_argument("A color pipeline's vertex program reads location " +
					std::to_string(input.Location) + ", which ColorVertex does not have");
			attributes.push_back(ColorVertexLayout[input.Location]);
		}
		const std::array<VkFormat, 2> formats{ desc.ColorFormat, desc.MotionFormat };
		const auto color = desc.Overdraw ? AdditiveBlend() : state.Blends ? StraightAlphaBlend() : WriteColor();
		const bool motion = state.WritesMotion && !desc.Overdraw;
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ color,
			WriteColor(motion ? VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT : 0) };
		const std::size_t colors = !state.Color ? 0 : desc.MotionFormat != VK_FORMAT_UNDEFINED ? 2 : 1;

		GraphicsPipelineDesc pipeline;
		pipeline.Label = "color";
		pipeline.Layout = m_Handles.Layout;
		pipeline.VertexWords = desc.VertexWords;
		pipeline.FragmentWords = desc.FragmentWords;
		pipeline.FragmentSpecialization = specialized ? &specialization : nullptr;
		pipeline.Bindings = std::span(&binding, 1);
		pipeline.Attributes = attributes;
		pipeline.Polygon = state.Polygon;
		pipeline.DepthBiasConstant = state.BiasConstant;
		pipeline.DepthBiasSlope = state.BiasSlope;
		// Clamping keeps casters nearer the light than a cascade's near plane, where the device can.
		pipeline.DepthClamp = desc.PipelineMode == Mode::Shadow && desc.DepthClamp;
		pipeline.ColorFormats = std::span(formats).first(colors);
		pipeline.ColorWrites = std::span(writes).first(colors);
		pipeline.DepthFormat = desc.DepthFormat;
		pipeline.DepthTest = state.DepthTest;
		pipeline.DepthWrite = state.DepthWrite;
		pipeline.DepthCompare = state.DepthCompare;
		m_Handles.Pipeline = CreateGraphicsPipeline(device, pipeline);
	}

	void VulkanColorPipeline::Bind(VkCommandBuffer commands,
		VkDescriptorSet texture) const
	{
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Pipeline);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout,
			0, 1, &texture, 0, nullptr);
	}

	void VulkanColorPipeline::BindFrame(VkCommandBuffer commands, VkDescriptorSet frame) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout,
			1, 1, &frame, 0, nullptr);
	}

	void VulkanColorPipeline::BindScene(VkCommandBuffer commands, VkDescriptorSet scene) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout,
			2, 1, &scene, 0, nullptr);
	}

	void VulkanColorPipeline::PushView(VkCommandBuffer commands, std::uint32_t view) const
	{
		vkCmdPushConstants(commands, m_Handles.Layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(view), &view);
	}

	void VulkanColorPipeline::BindVoxels(VkCommandBuffer commands, VkDescriptorSet voxels) const
	{
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_Handles.Layout,
			3, 1, &voxels, 0, nullptr);
	}

	void VulkanColorPipeline::PushVertexConstants(VkCommandBuffer commands, std::span<const std::byte> constants) const
	{
		vkCmdPushConstants(commands, m_Handles.Layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
			static_cast<std::uint32_t>(constants.size()), constants.data());
	}
}
