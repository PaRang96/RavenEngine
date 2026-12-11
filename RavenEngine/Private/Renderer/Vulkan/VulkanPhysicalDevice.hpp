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
		// Optional: line polygon mode for the wireframe debug view (docs/HotReloadDesign.md, H3).
		bool FillModeNonSolid = false;
		// Optional: anisotropic texture filtering, up to 16x (docs/VisualQualityDesign.md, T13); 0 without it.
		float MaxAnisotropy = 0.0f;
		// Optional: shadow casters nearer the sun than a cascade clamp to its near plane
		// (docs/VisualQualityDesign.md, T8); without it the cascade reaches further toward the sun.
		bool DepthClamp = false;
		// Optional: fragment programs that write storage images, which fill the voxel copy
		// (docs/GlobalIlluminationDesign.md, G1); without it there is no voxel copy or voxel view.
		bool FragmentStoresAndAtomics = false;
	};

	VulkanPhysicalDevice SelectVulkanPhysicalDevice(
		VkInstance instance, VkSurfaceKHR surface, GpuPreference preference);
}
