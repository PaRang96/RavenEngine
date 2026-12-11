// VkPhysicalDevicePortabilitySubsetFeaturesKHR is a provisional (beta) structure; only this file reads it.
#define VK_ENABLE_BETA_EXTENSIONS
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
		constexpr const char* PortabilitySubset =
			"VK_KHR_portability_subset";


		struct FeatureSupport
		{
			bool TimelineSemaphore = false;
			bool DynamicRendering = false;
			bool Synchronization2 = false;
			bool DescriptorIndexing = false;
			bool MultiDrawIndirect = false;
			bool DrawIndirectFirstInstance = false;
			bool FillModeNonSolid = false;
			bool SamplerAnisotropy = false;
			bool DepthClamp = false;
			bool IndependentBlend = false;
			bool FragmentStoresAndAtomics = false;
		};

		// Extension feature structures are chained only when the extension is present.
		FeatureSupport QueryFeatures(VkPhysicalDevice device, bool dynamicRenderingExtension,
			bool synchronization2Extension)
		{
			VkPhysicalDeviceSynchronization2FeaturesKHR synchronization2{};
			synchronization2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
			VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamicRendering{};
			dynamicRendering.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
			VkPhysicalDeviceVulkan12Features vulkan12{};
			vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
			void* chain = nullptr;
			if (synchronization2Extension)
			{
				synchronization2.pNext = chain;
				chain = &synchronization2;
			}
			if (dynamicRenderingExtension)
			{
				dynamicRendering.pNext = chain;
				chain = &dynamicRendering;
			}
			vulkan12.pNext = chain;
			VkPhysicalDeviceFeatures2 features{};
			features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
			features.pNext = &vulkan12;
			vkGetPhysicalDeviceFeatures2(device, &features);
			return {
				vulkan12.timelineSemaphore == VK_TRUE,
				dynamicRendering.dynamicRendering == VK_TRUE,
				synchronization2.synchronization2 == VK_TRUE,
				// The bindless texture array (docs/GpuDrivenDesign.md, G4).
				vulkan12.descriptorIndexing == VK_TRUE && vulkan12.runtimeDescriptorArray == VK_TRUE &&
					vulkan12.descriptorBindingPartiallyBound == VK_TRUE &&
					vulkan12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE &&
					vulkan12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
					vulkan12.descriptorBindingUpdateUnusedWhilePending == VK_TRUE,
				// One fixed-count indirect draw whose commands start at their mesh's region (G5).
				features.features.multiDrawIndirect == VK_TRUE,
				features.features.drawIndirectFirstInstance == VK_TRUE,
				features.features.fillModeNonSolid == VK_TRUE,
				features.features.samplerAnisotropy == VK_TRUE,
				features.features.depthClamp == VK_TRUE,
				features.features.independentBlend == VK_TRUE,
				features.features.fragmentStoresAndAtomics == VK_TRUE,
			};
		}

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
			bool hasPortabilitySubset = false;
			bool hasDynamicRendering = false;
			bool hasSynchronization2 = false;

			for (const auto& extension : extensions)
			{
				if (std::strcmp(extension.extensionName,
					VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
					hasSwapchain = true;

				if (std::strcmp(extension.extensionName,
					PortabilitySubset) == 0)
					hasPortabilitySubset = true;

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
			const auto support = QueryFeatures(device, hasDynamicRendering, hasSynchronization2);
			std::string missing;
			const auto require = [&missing](bool present, const char* feature)
			{
				if (!present)
					missing += (missing.empty() ? "" : ", ") + std::string(feature);
			};
			require(support.TimelineSemaphore, "timelineSemaphore");
			require(hasDynamicRendering && support.DynamicRendering, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
			require(hasSynchronization2 && support.Synchronization2, VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
			require(support.DescriptorIndexing, "descriptor indexing for bindless textures");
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
			require(support.MultiDrawIndirect, "multiDrawIndirect");
			require(support.DrawIndirectFirstInstance, "drawIndirectFirstInstance");
			// The scene's motion target is written by some pipelines and not others (docs/VisualQualityDesign.md,
			// V-C).
			require(support.IndependentBlend, "independentBlend");
			if (!missing.empty())
			{
				rejected.push_back(name + " lacks " + missing);
				continue;
			}

			selected.Extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
			selected.Extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
			selected.Extensions.push_back(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
			if (hasPortabilitySubset)
			{
				selected.Extensions.push_back(PortabilitySubset);
				selected.PortabilitySubset = true;
				selected.PortabilityGaps = QueryPortabilityGaps(device);
			}
			selected.FillModeNonSolid = support.FillModeNonSolid;
			selected.DepthClamp = support.DepthClamp;
			selected.FragmentStoresAndAtomics = support.FragmentStoresAndAtomics;
			selected.MaxAnisotropy = support.SamplerAnisotropy ?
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