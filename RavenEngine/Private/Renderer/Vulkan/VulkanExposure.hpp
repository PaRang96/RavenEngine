#pragma once

#include "Renderer/Vulkan/VulkanReadbackCompute.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <cstdint>
#include <optional>
#include <span>

namespace Raven
{
	// Automatic exposure's measurement (docs/VisualQualityDesign.md, V5): a GPU histogram of the scene's
	// luminance, read back once the frame has completed. The camera adapts toward the exposure the histogram's
	// middle part calls for; the few frames of delay disappear in an adaptation that takes about a second.
	class VulkanExposure
	{
	public:
		static constexpr std::uint32_t BinCount = RAVEN_EXPOSURE_BINS;
		// The histogram's range of log2 luminance in cd/m² (ExposureHistogram.comp.hlsl).
		static constexpr float MinLog = static_cast<float>(RAVEN_EXPOSURE_MIN_LOG);
		static constexpr float LogRange = static_cast<float>(RAVEN_EXPOSURE_LOG_RANGE);

		// ExposureHistogram.comp.hlsl's push constants.
		struct Constants
		{
			std::uint32_t Element = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			// One over the exposure the frame was drawn with.
			float InverseExposure = 1.0f;
		};

		VulkanExposure(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice, VulkanFrameTimeline& timeline,
			VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words);

		static ShaderInterface GetInterface();
		void ReplacePipeline(std::span<const std::uint32_t> words) { m_Pass.ReplacePipeline(words); }

		// Outside rendering, after the scene pass: the histogram of the scene's color image.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const Constants& constants) const;
		// After the slot's previous frame has completed: the EV100 that exposes its luminance as a camera's meter
		// would (the mean log luminance between the 10th and 90th percentiles, at calibration constant 12.5),
		// or nothing when it measured no pixel.
		std::optional<float> ReadEv100(std::size_t slot) const;

	private:
		VulkanReadbackCompute m_Pass;
	};
}
