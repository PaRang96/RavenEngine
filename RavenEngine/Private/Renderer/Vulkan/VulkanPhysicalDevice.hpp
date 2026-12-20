#pragma once

#include <cstdint>

#include "Raven/Renderer/RendererConfig.hpp"

#include "Renderer/Vulkan/VulkanQueueFamilies.hpp"

#include <string>
#include <vector>

namespace Raven
{
	// Elements of the bindless texture array (docs/GpuDrivenDesign.md, G4); selection rejects a
	// device whose descriptor limits cannot hold it.
	inline constexpr std::uint32_t BindlessTextureCapacity = 4096;
	// Samplers in the same set, after the textures (VulkanTextureDescriptors).
	inline constexpr std::uint32_t BindlessSamplerCount = 2;

	// Every device feature the engine enables. VulkanPhysicalDevice.cpp's one table gives each its bit in the
	// feature structures and says whether selection requires it; device creation enables exactly the ones
	// selection found (CQ2-RRES-13), so a feature can no longer be checked at selection and left off at creation.
	enum class VulkanFeature : std::uint8_t
	{
		// Required (docs/RendererDesign.md, R1): Vulkan 1.2's timeline semaphores, dynamic rendering and
		// synchronization2.
		TimelineSemaphore,
		DynamicRendering,
		Synchronization2,
		// Required: the bindless texture array (docs/GpuDrivenDesign.md, G4), one requirement in six bits.
		DescriptorIndexing,
		RuntimeDescriptorArray,
		DescriptorBindingPartiallyBound,
		SampledImageArrayNonUniformIndexing,
		SampledImageUpdateAfterBind,
		UpdateUnusedWhilePending,
		// Required: one fixed-count indirect draw whose commands start at their mesh's region (G5).
		MultiDrawIndirect,
		DrawIndirectFirstInstance,
		// Required: the scene's motion target is written by some pipelines and not others
		// (docs/VisualQualityDesign.md, V-C).
		IndependentBlend,
		// Required: a clip distance that restores the near-plane clip depth clamp removes, for local lights' shadow
		// tiles (docs/VisualQualityDesign.md, V6b; found in docs/GlobalIlluminationDesign.md, G8).
		ClipDistance,
		// Optional: line polygon mode for the wireframe debug view (docs/HotReloadDesign.md, H3).
		FillModeNonSolid,
		// Optional: anisotropic texture filtering (docs/VisualQualityDesign.md, T13).
		SamplerAnisotropy,
		// Optional: shadow casters nearer the sun than a cascade clamp to its near plane
		// (docs/VisualQualityDesign.md, T8); without it the cascade reaches further toward the sun.
		DepthClamp,
		// Optional: fragment programs that write storage images, which fill the voxel copy
		// (docs/GlobalIlluminationDesign.md, G1); without it there is no voxel copy or voxel view.
		FragmentStoresAndAtomics,
		Count
	};

	// The feature structures the engine reads and enables, linked from Core. The extension structures are linked
	// only when their extension is present, since a device may reject a structure it does not know.
	struct VulkanFeatureChain
	{
		explicit VulkanFeatureChain(bool dynamicRenderingExtension = true, bool synchronization2Extension = true);
		VulkanFeatureChain(const VulkanFeatureChain&) = delete;
		VulkanFeatureChain& operator=(const VulkanFeatureChain&) = delete;

		VkPhysicalDeviceFeatures2 Core{};
		VkPhysicalDeviceVulkan12Features Vulkan12{};
		VkPhysicalDeviceDynamicRenderingFeaturesKHR DynamicRendering{};
		VkPhysicalDeviceSynchronization2FeaturesKHR Synchronization2{};
	};

	// Sets the bits of `features` (VulkanPhysicalDevice::Features) in a chain for device creation.
	void EnableVulkanFeatures(VulkanFeatureChain& chain, std::uint32_t features);

	struct VulkanPhysicalDevice
	{
		VkPhysicalDevice Handle = VK_NULL_HANDLE;
		VulkanQueueFamilies QueueFamilies{};
		VkPhysicalDeviceProperties Properties{};
		std::vector<const char*> Extensions;
		// The driver's name and version, such as "MoltenVK 1.4.2": on macOS two drivers can expose one GPU.
		std::string Driver;
		// Descriptors one set is guaranteed to hold. A driver below the bindless set's size may still create it
		// (MoltenVK does), so selection only prefers a driver at or above it.
		std::uint32_t MaxPerSetDescriptors = 0;
		// A driver layered on another graphics API (MoltenVK and KosmicKrisp on Metal) exposes
		// VK_KHR_portability_subset; these are the subset's features it lacks, logged once at startup (B0
		// contract 8, docs/RenderingContentDesign.md). The engine uses none of them.
		bool PortabilitySubset = false;
		std::vector<std::string> PortabilityGaps;
		// The features selection found, one bit per VulkanFeature: every required one, and the optional ones the
		// device has. Device creation enables exactly these.
		std::uint32_t Features = 0;
		// Anisotropic texture filtering, up to 16x (docs/VisualQualityDesign.md, T13); 0 without the feature.
		float MaxAnisotropy = 0.0f;

		bool Has(VulkanFeature feature) const
		{
			return (Features >> static_cast<std::uint32_t>(feature) & 1u) != 0;
		}
	};

	VulkanPhysicalDevice SelectVulkanPhysicalDevice(
		VkInstance instance, VkSurfaceKHR surface, GpuPreference preference);
}
