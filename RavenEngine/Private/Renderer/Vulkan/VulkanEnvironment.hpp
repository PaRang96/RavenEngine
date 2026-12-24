#pragma once

#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/SkyImage.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFullscreenPipeline.hpp"
#include "Renderer/Vulkan/VulkanMemory.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Raven
{
	class VulkanTextureDescriptors;

	// The sky and the light it gives (docs/VisualQualityDesign.md, V4). Each frame slot holds a reflection
	// map, an equirectangular image whose levels are the sky blurred for rising roughness, and a diffuse map,
	// the sky's light on a surface facing each direction; a split-sum table serves every slot. The sky is a
	// photograph, uploaded once with its mip chain, or a clear atmosphere computed for the sun into the
	// slot's own image. A slot rebuilds its maps only when what they show changed: a still sky costs nothing,
	// a rebuild of the computed sky about 0.5 ms on the minimum-spec laptop, so a sun that moves every frame
	// costs that every frame. Recorded outside rendering, before the scene samples the maps.
	class VulkanEnvironment
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		static constexpr std::uint32_t SpecularLevels = 6;

		// What the sky is this frame.
		// SameInputs (VulkanEnvironment.cpp) compares every member: a new one is added there too.
		struct Inputs
		{
			// A photograph, or null for the computed sky.
			std::shared_ptr<const SkyImage> Photo;
			// The photograph's scale to cd/m².
			float PhotoScale = 1.0f;
			// The turn from world azimuth to the photograph's.
			float RotationCos = 1.0f;
			float RotationSin = 0.0f;
			// Toward the sun.
			Vec3 Sun{ 0.0f, 0.0f, 1.0f };
			// The sun's illuminance at the ground in lux, and its color at luminance 1.
			float SunIlluminance = 0.0f;
			Vec3 SunColor{ 1.0f, 1.0f, 1.0f };
		};

		// Bindless elements the scene's shading and the sky read for one slot; zero before the slot's first build.
		struct Maps
		{
			std::uint32_t Specular = 0;
			std::uint32_t Diffuse = 0;
			std::uint32_t Table = 0;
			// The sky image the background draws: the photograph or the computed sky.
			std::uint32_t Sky = 0;
			float SkyScale = 1.0f;
		};

		struct Programs
		{
			std::span<const std::uint32_t> Vertex;
			std::span<const std::uint32_t> Atmosphere;
			std::span<const std::uint32_t> Specular;
			std::span<const std::uint32_t> Diffuse;
			std::span<const std::uint32_t> Table;
		};

		VulkanEnvironment(const VulkanDevice& device, VulkanFrameTimeline& timeline,
			VulkanTextureDescriptors& bindless, const Programs& programs);
		~VulkanEnvironment();

		// Builds the pipelines and adds their swap; frames in flight keep the previous ones (R3), and
		// once swapped every slot rebuilds its maps with the new ones.
		void PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps);

		// Builds what the slot's maps lack for these inputs. The slot's previous frame has completed.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless, const Inputs& inputs);
		Maps GetMaps(std::size_t slot) const noexcept;
		// The reflection, diffuse and table elements a slot's frame shades with once that frame's Record has run.
		// The frame uniform is written before the frame records, so this, not GetMaps, names the maps for a slot's
		// first frame, which its own Environment pass builds before the scene draws (V10 joint review). Sky is zero.
		Maps GetShadingMaps(std::size_t slot) const noexcept;

		VulkanEnvironment(const VulkanEnvironment&) = delete;
		VulkanEnvironment& operator=(const VulkanEnvironment&) = delete;

	private:
		struct Image;
		struct PipelineSet
		{
			std::shared_ptr<const VulkanFullscreenPipeline> Atmosphere;
			std::shared_ptr<const VulkanFullscreenPipeline> Specular;
			std::shared_ptr<const VulkanFullscreenPipeline> Diffuse;
			std::shared_ptr<const VulkanFullscreenPipeline> Table;
		};
		struct Slot
		{
			std::shared_ptr<Image> Atmosphere;
			std::shared_ptr<Image> Specular;
			std::shared_ptr<Image> Diffuse;
			// What the maps were built from, and with which pipelines; any difference rebuilds them.
			Inputs Built;
			std::uint64_t BuiltPipelines = 0;
			bool Ready = false;
			// A photograph's upload, read by this slot's frame until it completes.
			std::shared_ptr<const void> Staging;
		};

		std::shared_ptr<Image> CreateImage(std::uint32_t width, std::uint32_t height, std::uint32_t levels, VkFormat format,
			VkImageUsageFlags usage, const char* name);
		void UploadPhoto(VkCommandBuffer commands, const SkyImage& photo, Slot& slot);
		void Render(VkCommandBuffer commands, Image& target, std::uint32_t level, const VulkanFullscreenPipeline& pipeline,
			VkDescriptorSet bindless, std::span<const std::byte> constants) const;
		void Transition(VkCommandBuffer commands, Image& image, VkImageLayout layout, VkPipelineStageFlags2KHR stages,
			VkAccessFlags2KHR access, std::uint32_t firstLevel, std::uint32_t levelCount) const;
		void Downsample(VkCommandBuffer commands, Image& image) const;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VulkanTextureDescriptors& m_Bindless;
		std::shared_ptr<const PipelineSet> m_Pipelines;
		std::uint64_t m_PipelineGeneration = 1;
		std::shared_ptr<Image> m_Table;
		bool m_TableBuilt = false;
		// The photograph uploaded, and the decoded image it came from.
		std::shared_ptr<Image> m_Photo;
		std::shared_ptr<const SkyImage> m_PhotoSource;
		std::array<Slot, FrameSlots> m_Slots;
	};
}
