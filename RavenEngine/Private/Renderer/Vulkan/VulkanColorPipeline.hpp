#pragma once

#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace Raven
{
	class VulkanColorPipeline
	{
	public:
		// Lines draws triangle edges over the depth the filled pass wrote: the wireframe debug view
		// (docs/HotReloadDesign.md, H3). It needs the fillModeNonSolid device feature. Blend composites
		// straight alpha over the scene, depth-tested without writing depth: blended sprites (B0 contract 4).
		// Shadow writes depth only, with slope-scaled bias and, where the device has it, depth clamping, into a
		// shadow cascade (docs/VisualQualityDesign.md, T8); its fragment program, if any, only discards.
		// Depth writes the camera's depth only, before the scene pass, with the same vertex program as the lit
		// pipelines; Prepassed then shades only the surfaces whose depth equals it, so each pixel is lit once
		// (docs/VisualQualityDesign.md, V6 light cost). Outline writes outlined meshes' outline color into its own
		// image with its own depth, nearest first, without motion (V8). Voxelize draws with no attachment at all and no
		// depth test; its fragment program writes the voxel copy's images (docs/GlobalIlluminationDesign.md, G1).
		enum class Mode { Fill, Lines, Blend, Shadow, Depth, Prepassed, Outline, Voxelize };

		// Set 0 is the bindless texture array (G4), set 1 the frame uniform (R4) and set 2 the GPU scene (G5).
		// Vertices come from the shared pool; objects come from the scene set. Every layout has the vertex stage's
		// view index as its push constant (Color.vert.hlsl's RavenView).
		struct Desc
		{
			Mode PipelineMode = Mode::Fill;
			// Undefined exactly for the depth-only modes (Shadow, Depth), which may also have no fragment program.
			VkFormat ColorFormat = VK_FORMAT_UNDEFINED;
			// A scene pipeline's second color attachment, for motion vectors (docs/VisualQualityDesign.md, V-C);
			// Fill and Prepassed pipelines write it, Lines and Blend pipelines leave the surface below in charge.
			// Outline pipelines have none.
			VkFormat MotionFormat = VK_FORMAT_UNDEFINED;
			VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
			VkDescriptorSetLayout TextureLayout = VK_NULL_HANDLE;
			VkDescriptorSetLayout FrameLayout = VK_NULL_HANDLE;
			VkDescriptorSetLayout SceneLayout = VK_NULL_HANDLE;
			std::span<const std::uint32_t> VertexWords;
			std::span<const std::uint32_t> FragmentWords;
			// The ColorVertex attributes the vertex program reads, from its fixed interface (EngineShaderInterfaces.hpp).
			std::span<const ShaderStageVariable> VertexInputs;
			// Turns on the fragment program's cut-out discard (specialization constant 0).
			bool Cutout = false;
			// The overdraw view (docs/VisualQualityDesign.md, V10, T14): the mode's depth test and depth writes, but the
			// fragment program counts (specialization constant 1) and the color adds up, without motion.
			bool Overdraw = false;
			// Lit materials only (docs/GlobalIlluminationDesign.md, G8): whether the fragment program reads GI's
			// images (specialization constant 3) and the debug view (constant 4). Clearing one compiles its reads out,
			// for the frames that do not use them.
			bool GlobalIllumination = true;
			bool DebugViews = true;
			// Shadow mode only, where the device has depth clamping.
			bool DepthClamp = false;
			// Voxelize mode only: set 3, the voxel copy's images, and the size of the vertex stage's push constants, which
			// start with the view index.
			VkDescriptorSetLayout VoxelLayout = VK_NULL_HANDLE;
			std::uint32_t VertexConstantBytes = sizeof(std::uint32_t);
		};

		VulkanColorPipeline(const VulkanDevice& device, const Desc& desc);

		void Bind(VkCommandBuffer commands, VkDescriptorSet texture) const;
		// Binding set 0 later leaves this set in place, since every lit pipeline shares the layout.
		void BindFrame(VkCommandBuffer commands, VkDescriptorSet frame) const;
		void BindScene(VkCommandBuffer commands, VkDescriptorSet scene) const;
		// The view the vertex stage draws: 0 is the camera, then the shadow cascades (T3).
		void PushView(VkCommandBuffer commands, std::uint32_t view) const;
		// Voxelize mode: the voxel copy's set, and the vertex stage's whole push constants, view index included. Both
		// stay in place across the pipelines RecordDraw binds, since every voxelize pipeline shares the layout.
		void BindVoxels(VkCommandBuffer commands, VkDescriptorSet voxels) const;
		void PushVertexConstants(VkCommandBuffer commands, std::span<const std::byte> constants) const;

	private:
		VulkanPipelineHandles m_Handles;
	};
}
