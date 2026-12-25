// VkPhysicalDevicePortabilitySubsetFeaturesKHR is a provisional (beta) structure; only this file reads it.
#define VK_ENABLE_BETA_EXTENSIONS
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
#if defined(VK_KHR_portability_subset)
		constexpr const char* PortabilitySubset =
			"VK_KHR_portability_subset";
#endif

		// One row per VulkanFeature, in its order: where its bit sits in the chain, and, for a required feature,
		// its name in the rejection message (rows with one name are one requirement).
		struct FeatureRow
		{
			VulkanFeature Feature;
			const char* Required;
			VkBool32& (*Bit)(VulkanFeatureChain&);
		};

		constexpr FeatureRow Features[]
		{
			{ VulkanFeature::TimelineSemaphore, "timelineSemaphore",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Vulkan12.timelineSemaphore; } },
			{ VulkanFeature::DynamicRendering, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.DynamicRendering.dynamicRendering; } },
			{ VulkanFeature::Synchronization2, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Synchronization2.synchronization2; } },
			{ VulkanFeature::DescriptorIndexing, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Vulkan12.descriptorIndexing; } },
			{ VulkanFeature::RuntimeDescriptorArray, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Vulkan12.runtimeDescriptorArray; } },
			{ VulkanFeature::DescriptorBindingPartiallyBound, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Vulkan12.descriptorBindingPartiallyBound; } },
			{ VulkanFeature::SampledImageArrayNonUniformIndexing, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32&
				{ return chain.Vulkan12.shaderSampledImageArrayNonUniformIndexing; } },
			{ VulkanFeature::SampledImageUpdateAfterBind, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32&
				{ return chain.Vulkan12.descriptorBindingSampledImageUpdateAfterBind; } },
			{ VulkanFeature::UpdateUnusedWhilePending, "descriptor indexing for bindless textures",
				[](VulkanFeatureChain& chain) -> VkBool32&
				{ return chain.Vulkan12.descriptorBindingUpdateUnusedWhilePending; } },
			{ VulkanFeature::MultiDrawIndirect, "multiDrawIndirect",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.multiDrawIndirect; } },
			{ VulkanFeature::DrawIndirectFirstInstance, "drawIndirectFirstInstance",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.drawIndirectFirstInstance; } },
			{ VulkanFeature::IndependentBlend, "independentBlend",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.independentBlend; } },
			{ VulkanFeature::ClipDistance, "shaderClipDistance",
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.shaderClipDistance; } },
			{ VulkanFeature::FillModeNonSolid, nullptr,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.fillModeNonSolid; } },
			{ VulkanFeature::SamplerAnisotropy, nullptr,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.samplerAnisotropy; } },
			{ VulkanFeature::DepthClamp, nullptr,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.depthClamp; } },
			{ VulkanFeature::FragmentStoresAndAtomics, nullptr,
				[](VulkanFeatureChain& chain) -> VkBool32& { return chain.Core.features.fragmentStoresAndAtomics; } },
		};

		constexpr bool RowsInOrder()
		{
			for (std::size_t index = 0; index < std::size(Features); ++index)
				if (static_cast<std::size_t>(Features[index].Feature) != index)
					return false;
			return std::size(Features) == static_cast<std::size_t>(VulkanFeature::Count);
		}
		static_assert(RowsInOrder(), "Features needs one row per VulkanFeature, in its order");
		static_assert(static_cast<std::size_t>(VulkanFeature::Count) <= 32, "VulkanPhysicalDevice::Features is 32 bits");

		constexpr std::uint32_t FeatureBit(VulkanFeature feature)
		{
			return 1u << static_cast<std::uint32_t>(feature);
		}

#if defined(VK_KHR_portability_subset)
		// The portability subset's features the device lacks, by name.
		std::vector<std::string> QueryPortabilityGaps(VkPhysicalDevice device)
		{
			VkPhysicalDevicePortabilitySubsetFeaturesKHR subset{};
			subset.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR;
			VkPhysicalDeviceFeatures2 features{};
			features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
			features.pNext = &subset;
			vkGetPhysicalDeviceFeatures2(device, &features);
			const std::pair<VkBool32, const char*> named[]
			{
				{ subset.constantAlphaColorBlendFactors, "constantAlphaColorBlendFactors" },
				{ subset.events, "events" },
				{ subset.imageViewFormatReinterpretation, "imageViewFormatReinterpretation" },
				{ subset.imageViewFormatSwizzle, "imageViewFormatSwizzle" },
				{ subset.imageView2DOn3DImage, "imageView2DOn3DImage" },
				{ subset.multisampleArrayImage, "multisampleArrayImage" },
				{ subset.mutableComparisonSamplers, "mutableComparisonSamplers" },
				{ subset.pointPolygons, "pointPolygons" },
				{ subset.samplerMipLodBias, "samplerMipLodBias" },
				{ subset.separateStencilMaskRef, "separateStencilMaskRef" },
				{ subset.shaderSampleRateInterpolationFunctions, "shaderSampleRateInterpolationFunctions" },
				{ subset.tessellationIsolines, "tessellationIsolines" },
				{ subset.tessellationPointMode, "tessellationPointMode" },
				{ subset.triangleFans, "triangleFans" },
				{ subset.vertexAttributeAccessBeyondStride, "vertexAttributeAccessBeyondStride" },
			};
			std::vector<std::string> gaps;
			for (const auto& [supported, name] : named)
				if (supported != VK_TRUE)
					gaps.emplace_back(name);
			return gaps;
		}
#endif
	}

	VulkanFeatureChain::VulkanFeatureChain(bool dynamicRenderingExtension, bool synchronization2Extension)
	{
		Core.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		Vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
		DynamicRendering.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
		Synchronization2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
		void* next = nullptr;
		if (synchronization2Extension)
		{
			Synchronization2.pNext = next;
			next = &Synchronization2;
		}
		if (dynamicRenderingExtension)
		{
			DynamicRendering.pNext = next;
			next = &DynamicRendering;
		}
		Vulkan12.pNext = next;
		Core.pNext = &Vulkan12;
	}

	void EnableVulkanFeatures(VulkanFeatureChain& chain, std::uint32_t features)
	{
		for (const auto& row : Features)
			if ((features & FeatureBit(row.Feature)) != 0)
				row.Bit(chain) = VK_TRUE;
	}

	VulkanPhysicalDevice SelectVulkanPhysicalDevice(
		VkInstance instance, VkSurfaceKHR surface, GpuPreference preference)
	{
		const auto devices = EnumerateVulkan<VkPhysicalDevice>(
			[instance](std::uint32_t* count, VkPhysicalDevice* values)
			{
				return vkEnumeratePhysicalDevices(instance, count, values);
			},
			"Could not enumerate Vulkan physical devices");

		if (devices.empty())
			throw std::runtime_error("No Vulkan physical devices available");

		// Devices that can present but miss a Vulkan 1.2 requirement, for the final error.
		std::vector<std::string> rejected;
		// Prefer a discrete GPU, then an integrated one, or the reverse when asked; enumeration
		// order breaks ties. Order alone is no preference: on hybrid laptops it depends on the driver.
		// Between drivers for one kind of GPU, the one whose limits guarantee the bindless set wins (on macOS,
		// KosmicKrisp over MoltenVK when both are installed).
		const bool integratedFirst = preference == GpuPreference::Integrated;
		const auto rank = [integratedFirst](const VulkanPhysicalDevice& device)
		{
			int type = 0;
			switch (device.Properties.deviceType)
			{
			case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: type = integratedFirst ? 1 : 2; break;
			case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: type = integratedFirst ? 2 : 1; break;
			default: break;
			}
			const bool holdsBindless = device.MaxPerSetDescriptors >= BindlessTextureCapacity + BindlessSamplerCount;
			return type * 2 + (holdsBindless ? 1 : 0);
		};
		std::optional<VulkanPhysicalDevice> best;

		for (VkPhysicalDevice device : devices)
		{
			const auto queues = FindVulkanQueueFamilies(device, surface);
			if (!queues.IsComplete())
				continue;

			const auto extensions = EnumerateVulkan<VkExtensionProperties>(
				[device](std::uint32_t* count, VkExtensionProperties* values)
				{
					return vkEnumerateDeviceExtensionProperties(
						device, nullptr, count, values);
				},
				"Could not enumerate Vulkan device extensions");

			bool hasSwapchain = false;
#if defined(VK_KHR_portability_subset)
			bool hasPortabilitySubset = false;
#endif
			bool hasDynamicRendering = false;
			bool hasSynchronization2 = false;

			for (const auto& extension : extensions)
			{
				if (std::strcmp(extension.extensionName,
					VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
					hasSwapchain = true;

#if defined(VK_KHR_portability_subset)
				if (std::strcmp(extension.extensionName,
					PortabilitySubset) == 0)
					hasPortabilitySubset = true;
#endif

				if (std::strcmp(extension.extensionName,
					VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) == 0)
					hasDynamicRendering = true;

				if (std::strcmp(extension.extensionName,
					VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME) == 0)
					hasSynchronization2 = true;
			}

			if (!hasSwapchain)
				continue;

			std::uint32_t formatCount = 0;
			CheckVulkanResult(vkGetPhysicalDeviceSurfaceFormatsKHR(
				device, surface, &formatCount, nullptr),
				"Could not query Vulkan surface formats");

			std::uint32_t presentModeCount = 0;
			CheckVulkanResult(vkGetPhysicalDeviceSurfacePresentModesKHR(
				device, surface, &presentModeCount, nullptr),
				"Could not query Vulkan presentation modes");

			if (formatCount == 0 || presentModeCount == 0)
				continue;

			VkSurfaceCapabilitiesKHR capabilities{};
			CheckVulkanResult(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
				device, surface, &capabilities),
				"Could not query Vulkan surface capabilities");

			if ((capabilities.supportedUsageFlags &
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0)
				continue;

			VulkanPhysicalDevice selected{};
			selected.Handle = device;
			selected.QueueFamilies = queues;
			vkGetPhysicalDeviceProperties(device, &selected.Properties);

			// docs/RendererDesign.md, R1: Vulkan 1.2 with timeline semaphores, plus dynamic
			// rendering and synchronization2.
			const std::string name = selected.Properties.deviceName;
			if (selected.Properties.apiVersion < VK_API_VERSION_1_2)
			{
				rejected.push_back(name + " supports only Vulkan " +
					std::to_string(VK_API_VERSION_MAJOR(selected.Properties.apiVersion)) + "." +
					std::to_string(VK_API_VERSION_MINOR(selected.Properties.apiVersion)));
				continue;
			}
			// An extension's structure is chained only when the device has the extension, so its features read
			// as missing without it.
			VulkanFeatureChain support(hasDynamicRendering, hasSynchronization2);
			vkGetPhysicalDeviceFeatures2(device, &support.Core);
			std::string missing;
			for (const auto& row : Features)
			{
				if (row.Bit(support) == VK_TRUE)
					selected.Features |= FeatureBit(row.Feature);
				else if (row.Required && missing.find(row.Required) == std::string::npos)
					missing += (missing.empty() ? "" : ", ") + std::string(row.Required);
			}
			// The bindless array's capacity must fit the update-after-bind limits, or the set layout
			// fails at startup with no reason given (B0 contract 8).
			{
				VkPhysicalDeviceVulkan11Properties vulkan11{};
				vulkan11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES;
				VkPhysicalDeviceVulkan12Properties vulkan12{};
				vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
				vulkan12.pNext = &vulkan11;
				VkPhysicalDeviceProperties2 properties{};
				properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
				properties.pNext = &vulkan12;
				vkGetPhysicalDeviceProperties2(device, &properties);
				selected.MaxPerSetDescriptors = vulkan11.maxPerSetDescriptors;
				selected.Driver = vulkan12.driverName;
				if (vulkan12.driverInfo[0] != '\0')
					selected.Driver += std::string(" ") + vulkan12.driverInfo;
				const auto images = std::min(vulkan12.maxDescriptorSetUpdateAfterBindSampledImages,
					vulkan12.maxPerStageDescriptorUpdateAfterBindSampledImages);
				if (images < BindlessTextureCapacity)
					missing += (missing.empty() ? "" : ", ") + std::string("room for ") +
						std::to_string(BindlessTextureCapacity) + " bindless textures (the limit is " +
						std::to_string(images) + ")";
			}
			if (!missing.empty())
			{
				rejected.push_back(name + " lacks " + missing);
				continue;
			}

			selected.Extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
			selected.Extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
			selected.Extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
#if defined(VK_KHR_portability_subset)
			if (hasPortabilitySubset)
			{
				selected.Extensions.push_back(PortabilitySubset);
				selected.PortabilitySubset = true;
				selected.PortabilityGaps = QueryPortabilityGaps(device);
			}
#endif
			selected.MaxAnisotropy = selected.Has(VulkanFeature::SamplerAnisotropy) ?
				std::min(16.0f, selected.Properties.limits.maxSamplerAnisotropy) : 0.0f;

			if (!best || rank(selected) > rank(*best))
				best = std::move(selected);
		}

		if (best)
			return std::move(*best);

		if (!rejected.empty())
		{
			std::string message = "No Vulkan GPU meets RavenEngine's Vulkan 1.2 requirements:";
			for (const auto& reason : rejected)
				message += "\n  " + reason;
			throw std::runtime_error(message);
		}
		throw std::runtime_error(
			"No Vulkan GPU supports graphics with compute, presentation, "
			"and swapchain rendering");
	}
}
