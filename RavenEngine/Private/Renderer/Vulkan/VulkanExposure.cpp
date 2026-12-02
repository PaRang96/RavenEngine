#include "Renderer/Vulkan/VulkanExposure.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Raven
{
	// Each group covers 64 x 64 texels: 16 x 16 threads, one pixel in each block of RAVEN_EXPOSURE_SAMPLE_STRIDE
	// texels across.
	VulkanExposure::VulkanExposure(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout, std::span<const std::uint32_t> words)
		: m_Pass(device, physicalDevice, timeline, bindlessLayout, words,
			{ "exposure histogram", std::vector<std::uint32_t>(BinCount, 0u), static_cast<std::uint32_t>(sizeof(Constants)),
				16 * RAVEN_EXPOSURE_SAMPLE_STRIDE })
	{
	}

	ShaderInterface VulkanExposure::GetInterface()
	{
		return VulkanReadbackCompute::GetInterface({ offsetof(Constants, Element), offsetof(Constants, Width),
			offsetof(Constants, Height), offsetof(Constants, InverseExposure) }, { 16, 16, 1 });
	}

	void VulkanExposure::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
		const Constants& constants) const
	{
		m_Pass.Record(commands, slot, bindless, std::as_bytes(std::span(&constants, 1)), constants.Width, constants.Height);
	}

	std::optional<float> VulkanExposure::ReadEv100(std::size_t slot) const
	{
		const auto bins = m_Pass.Read(slot);
		if (bins.size() != BinCount)
			return std::nullopt;
		double total = 0.0;
		for (const auto count : bins)
			total += count;
		if (total < 1.0)
			return std::nullopt;
		// The mean log luminance of the pixels between the 10th and 90th percentiles: the darkest shadows and the
		// sun do not swing the exposure.
		const double low = total * 0.1;
		const double high = total * 0.9;
		double seen = 0.0;
		double weighted = 0.0;
		double counted = 0.0;
		for (std::uint32_t bin = 0; bin < BinCount; ++bin)
		{
			const double start = seen;
			seen += bins[bin];
			const double inside = std::max(0.0, std::min(seen, high) - std::max(start, low));
			if (inside <= 0.0)
				continue;
			const double logLuminance = MinLog + (bin + 0.5) * LogRange / BinCount;
			weighted += logLuminance * inside;
			counted += inside;
		}
		if (counted <= 0.0)
			return std::nullopt;
		// EV100 = log2(L * S / K) with ISO S = 100 and the meter calibration K = 12.5.
		return static_cast<float>(weighted / counted + std::log2(100.0 / 12.5));
	}
}
