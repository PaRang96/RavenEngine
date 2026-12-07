#pragma once

#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"
#include "Raven/Renderer/TextureDesc.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace Raven
{
	class VulkanTexture;

	// One element per texture of the bindless array that lit, sprite and overlay shaders index
	// (docs/GpuDrivenDesign.md, G4), and the fixed sampler set beside it (FD-21). Per-texture sets went
	// with the CPU sprite path (docs/RenderingContentDesign.md, B5).
	class VulkanTextureDescriptors
	{
	public:
		// Elements of the bindless array; the first texture created (the context's white) is element 0.
		static constexpr std::uint32_t BindlessCapacity = BindlessTextureCapacity;
		// Elements 1 to EngineReserve belong to engine textures (glyph pages, UI, the render graph's
		// images with a sampled and a storage element each, SMAA's lookups, environment maps), so content
		// can never starve them; content takes the rest (B0 contract 8). Element 0 stays white. 64 ran
		// out with SMAA on in V10 (docs/VisualQualityDesign.md); 256 leaves room for M8's later passes.
		static constexpr std::uint32_t EngineReserve = 256;

		// maxAnisotropy above 1 filters both samplers anisotropically (docs/VisualQualityDesign.md, T13).
		VulkanTextureDescriptors(const VulkanDevice& device, float maxAnisotropy);
		~VulkanTextureDescriptors();

		// Set 0 of the lit pipeline: the bindless array and the sampler set.
		VkDescriptorSetLayout GetBindlessLayout() const { return m_BindlessLayout; }
		VkDescriptorSet GetBindlessSet() const { return m_BindlessSet; }
		// Assigns the texture its bindless element from its class. A full content class gives the
		// texture the white element, logged once per fill, instead of failing the load.
		void CreateBinding(VulkanTexture& texture, TextureUse use = TextureUse::Content);
		// Elements in use per class, for the resource stats.
		std::uint32_t GetEngineElements() const noexcept { return m_Classes[0].Used; }
		std::uint32_t GetContentElements() const noexcept { return m_Classes[1].Used; }
		// The texture's frames have completed (R3), so its element can be reused.
		void ReleaseBinding(const VulkanTexture& texture) noexcept;
		// Points target's element at contents' image. The caller completes earlier GPU use first.
		void WriteBinding(const VulkanTexture& target, const VulkanTexture& contents) const noexcept;
		// A render-graph image that later passes sample (docs/VisualQualityDesign.md, T2): an engine element
		// naming view in layout. Returns 0, the white element, when the engine elements are full.
		std::uint32_t BindView(VkImageView view, VkImageLayout layout);
		// The frames that sampled element have completed (R3), so it can be reused.
		void ReleaseElement(std::uint32_t element) noexcept;

		VulkanTextureDescriptors(const VulkanTextureDescriptors&) = delete;
		VulkanTextureDescriptors& operator=(const VulkanTextureDescriptors&) = delete;

	private:
		// The next free element of the class, or 0 when it is full (reported once per fill).
		std::uint32_t AllocateElement(TextureUse use);
		void WriteElement(std::uint32_t element, const VulkanTexture& contents) const noexcept;
		void WriteView(std::uint32_t element, VkImageView view, VkImageLayout layout) const noexcept;
		void Destroy() noexcept;

		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_BindlessLayout = VK_NULL_HANDLE;
		VkDescriptorPool m_BindlessPool = VK_NULL_HANDLE;
		VkDescriptorSet m_BindlessSet = VK_NULL_HANDLE;
		// Clamp and repeat (FD-21), at bindless binding 1.
		static constexpr std::size_t SamplerCount = BindlessSamplerCount;
		std::array<VkSampler, SamplerCount> m_Samplers{};
		struct ElementClass
		{
			std::uint32_t First = 0;
			std::uint32_t End = 0;
			std::uint32_t Next = 0;
			std::uint32_t Used = 0;
			std::vector<std::uint32_t> Free;
			bool ReportedFull = false;
		};
		// Engine, then content.
		std::array<ElementClass, 2> m_Classes{ { { 1, 1 + EngineReserve, 1 }, { 1 + EngineReserve, BindlessCapacity, 1 + EngineReserve } } };
		// Element 0, the white texture: freed elements are pointed at it until reused.
		VkImageView m_WhiteView = VK_NULL_HANDLE;
	};
}
