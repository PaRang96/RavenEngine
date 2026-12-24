#pragma once

#include "Raven/Math/Transform.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace Raven
{
	// Ambient occlusion (docs/VisualQualityDesign.md, V7, T10): ground-truth ambient occlusion (GTAO, Jimenez 2016,
	// in the form of Intel's XeGTAO) at a reduced resolution from the depth prepass, then a depth-aware blur: half the
	// scene's render size at high quality, a quarter at low (V10). Two compute passes, each writing a reduced rgba16f image
	// the render graph owns: x the occlusion's visibility
	// (1 open, 0 closed), y the view depth in metres, which the blur and the shading's upsampling weigh by. Set 0
	// is the bindless array the depth and the first image are read through; set 1 binding 0 is the image written.
	class VulkanAmbientOcclusion
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// Each group covers 8 x 8 texels of the reduced image.
		static constexpr std::uint32_t GroupTexels = 8;

		// AmbientTrace.comp.hlsl's push constants.
		struct TraceConstants
		{
			// The scene depth's bindless element and the depth image's size.
			std::uint32_t Depth = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			// Counts frames, so the noise turns and temporal anti-aliasing averages it.
			std::uint32_t Frame = 0;
			// The camera projection's (0, 0), (1, 1), (2, 2) and (2, 3): view positions from depth.
			Vec4 Projection;
			// X the world radius in metres, Y 1 for a perspective camera, Z the reduced image's width, W its height;
			// the shader divides the depth image's size by them for the block each texel stands for.
			Vec4 Settings;
		};
		static_assert(sizeof(TraceConstants) == 48);

		// AmbientBlur.comp.hlsl's push constants.
		struct BlurConstants
		{
			// The traced image's bindless element and its size.
			std::uint32_t Input = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::uint32_t Padding = 0;
		};
		static_assert(sizeof(BlurConstants) == 16);

		VulkanAmbientOcclusion(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
			std::span<const std::uint32_t> traceWords, std::span<const std::uint32_t> blurWords);
		~VulkanAmbientOcclusion();

		static ShaderInterface GetTraceInterface();
		static ShaderInterface GetBlurInterface();
		// Both programs publish together; frames in flight keep the previous pipelines (R3).
		void ReplacePipelines(std::span<const std::uint32_t> traceWords, std::span<const std::uint32_t> blurWords);

		// After the render graph compiles, and whenever it is rebuilt: the images each slot's passes write.
		void BindTargets(std::size_t slot, VkImageView traced, VkImageView blurred);
		// Outside rendering: one pass each, writing the slot's images over their whole extent.
		void RecordTrace(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const TraceConstants& constants,
			VkExtent2D extent) const;
		void RecordBlur(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const BlurConstants& constants,
			VkExtent2D extent) const;

		VulkanAmbientOcclusion(const VulkanAmbientOcclusion&) = delete;
		VulkanAmbientOcclusion& operator=(const VulkanAmbientOcclusion&) = delete;

	private:
		struct Pipelines;
		std::shared_ptr<const Pipelines> CreatePipelines(std::span<const std::uint32_t> traceWords,
			std::span<const std::uint32_t> blurWords) const;
		void Record(VkCommandBuffer commands, VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet target,
			VkDescriptorSet bindless, std::span<const std::byte> constants, VkExtent2D extent) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_TargetLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_TraceLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_BlurLayout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		// Per slot: the traced image's set, then the blurred image's.
		std::array<std::array<VkDescriptorSet, 2>, FrameSlots> m_Targets{};
		std::shared_ptr<const Pipelines> m_Pipelines;
	};
}
