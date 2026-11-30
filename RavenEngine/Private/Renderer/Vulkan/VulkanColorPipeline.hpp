#pragma once

#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"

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
		// (docs/VisualQualityDesign.md, V6 light cost).
		enum class Mode { Fill, Lines, Blend, Shadow, Depth, Prepassed };

		// Set 0 is the bindless texture array (G4), set 1 the frame uniform (R4) and set 2 the GPU
		// scene (G5). Vertices come from the shared pool; objects come from the scene set. Every layout has
		// the vertex stage's view index as its push constant (Color.vert.hlsl's RavenView). A shadow pipeline
		// has no color attachment (colorFormat undefined) and may have no fragment program.
		// vertexInputs are the ColorVertex attributes the vertex program reads, from its fixed
		// interface (LitShaderInterfaces.hpp); only those are declared, so none goes unconsumed.
		// A scene pipeline has a second color attachment, motionFormat, for motion vectors (docs/VisualQualityDesign.md,
		// V-C); Fill pipelines write it, Lines and Blend pipelines leave the surface below them in charge.
		VulkanColorPipeline(const VulkanDevice& device, VkFormat colorFormat, VkFormat motionFormat, VkFormat depthFormat,
			VkDescriptorSetLayout textureLayout, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout,
			std::span<const std::uint32_t> vertexWords, std::span<const std::uint32_t> fragmentWords,
			std::span<const ShaderStageVariable> vertexInputs, Mode mode = Mode::Fill, bool cutout = false,
			bool depthClamp = false);
		~VulkanColorPipeline();

		VkPipeline Get() const { return m_Pipeline; }
		void Bind(VkCommandBuffer commands, VkDescriptorSet texture) const;
		// Binding set 0 later leaves this set in place, since every lit pipeline shares the layout.
		void BindFrame(VkCommandBuffer commands, VkDescriptorSet frame) const;
		void BindScene(VkCommandBuffer commands, VkDescriptorSet scene) const;
		// The view the vertex stage draws: 0 is the camera, then the shadow cascades (T3).
		void PushView(VkCommandBuffer commands, std::uint32_t view) const;

		VulkanColorPipeline(const VulkanColorPipeline&) = delete;
		VulkanColorPipeline& operator=(const VulkanColorPipeline&) = delete;

	private:
		void Destroy() noexcept;

		VkDevice m_Device = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkPipeline m_Pipeline = VK_NULL_HANDLE;
	};
}
