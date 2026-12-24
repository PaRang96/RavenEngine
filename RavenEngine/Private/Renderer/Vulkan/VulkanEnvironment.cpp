#include "Renderer/Vulkan/VulkanEnvironment.hpp"

#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"
#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		// Whether two frames' skies give the same maps; every member of Inputs is compared.
		bool SameInputs(const VulkanEnvironment::Inputs& a, const VulkanEnvironment::Inputs& b) noexcept
		{
			const auto same = [](const Vec3& x, const Vec3& y) { return x.X == y.X && x.Y == y.Y && x.Z == y.Z; };
			return a.Photo == b.Photo && a.PhotoScale == b.PhotoScale && a.RotationCos == b.RotationCos &&
				a.RotationSin == b.RotationSin && same(a.Sun, b.Sun) && a.SunIlluminance == b.SunIlluminance &&
				same(a.SunColor, b.SunColor);
		}

		constexpr VkFormat RadianceFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		constexpr VkFormat TableFormat = VK_FORMAT_R16G16_SFLOAT;
		// The computed sky, the reflection map's sharpest level, the diffuse map and the table.
		constexpr std::uint32_t AtmosphereWidth = 512;
		constexpr std::uint32_t SpecularWidth = 256;
		constexpr std::uint32_t DiffuseWidth = 32;
		constexpr std::uint32_t TableSize = 64;
		constexpr float SpecularSamples = 64.0f;
		constexpr float DiffuseSamples = 128.0f;
		constexpr float TableSamples = 256.0f;

		// EnvironmentPass.hlsli's push constants.
		struct EnvironmentConstants
		{
			Vec4 Sun;
			Vec4 SunColor;
			Vec4 Source;
			Vec4 Rotation;
			Vec4 Target;
		};

		// BrdfLut.frag.hlsl's push constants.
		struct TableConstants
		{
			float Width;
			float Height;
			float SampleCount;
			float Padding;
		};

		std::uint32_t LevelsFor(std::uint32_t width, std::uint32_t height)
		{
			return static_cast<std::uint32_t>(std::bit_width(std::max(width, height)));
		}
	}

	struct VulkanEnvironment::Image
	{
		const VulkanDevice* Device = nullptr;
		VulkanTextureDescriptors* Bindless = nullptr;
		VkImage Handle = VK_NULL_HANDLE;
		VulkanMemory::Allocation Allocation;
		VkImageView View = VK_NULL_HANDLE;
		std::vector<VkImageView> Levels;
		std::vector<VkImageLayout> Layouts;
		std::uint32_t Element = 0;
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		VkFormat Format = VK_FORMAT_UNDEFINED;

		~Image()
		{
			if (Element != 0)
				Bindless->ReleaseElement(Element);
			for (const auto level : Levels)
				vkDestroyImageView(Device->Get(), level, nullptr);
			if (View != VK_NULL_HANDLE)
				vkDestroyImageView(Device->Get(), View, nullptr);
			if (Handle != VK_NULL_HANDLE)
				Device->GetMemory().DestroyImage(Handle, Allocation);
		}
	};

	VulkanEnvironment::VulkanEnvironment(const VulkanDevice& device, VulkanFrameTimeline& timeline, VulkanTextureDescriptors& bindless, const Programs& programs)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Bindless(bindless)
	{
		VulkanPipelineSwaps::Apply([&](VulkanPipelineSwaps& swaps) { PreparePipelines(programs, swaps); });
		constexpr VkImageUsageFlags rendered = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
			VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		m_Table = CreateImage(TableSize, TableSize, 1, TableFormat, rendered, "environment table");
		for (auto& slot : m_Slots)
		{
			slot.Atmosphere = CreateImage(AtmosphereWidth, AtmosphereWidth / 2, LevelsFor(AtmosphereWidth, AtmosphereWidth / 2),
				RadianceFormat, rendered, "computed sky");
			slot.Specular = CreateImage(SpecularWidth, SpecularWidth / 2, SpecularLevels, RadianceFormat, rendered,
				"reflection map");
			slot.Diffuse = CreateImage(DiffuseWidth, DiffuseWidth / 2, 1, RadianceFormat, rendered, "diffuse sky map");
		}
	}

	VulkanEnvironment::~VulkanEnvironment() = default;

	void VulkanEnvironment::PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps)
	{
		const auto layout = m_Bindless.GetBindlessLayout();
		constexpr auto bytes = static_cast<std::uint32_t>(sizeof(EnvironmentConstants));
		auto set = std::make_shared<PipelineSet>();
		set->Atmosphere = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, RadianceFormat, layout,
			programs.Vertex, programs.Atmosphere, bytes, "computed sky");
		set->Specular = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, RadianceFormat, layout,
			programs.Vertex, programs.Specular, bytes, "reflection map");
		set->Diffuse = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, RadianceFormat, layout,
			programs.Vertex, programs.Diffuse, bytes, "diffuse sky map");
		set->Table = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, TableFormat, layout,
			programs.Vertex, programs.Table, static_cast<std::uint32_t>(sizeof(TableConstants)), "environment table");
		swaps.Add([this, next = std::move(set)]() mutable
		{
			if (m_Pipelines)
				m_Timeline.Retire(std::move(m_Pipelines));
			m_Pipelines = std::move(next);
			// New programs may give different maps.
			++m_PipelineGeneration;
			m_TableBuilt = false;
		});
	}

	std::shared_ptr<VulkanEnvironment::Image> VulkanEnvironment::CreateImage(std::uint32_t width, std::uint32_t height,
		std::uint32_t levels, VkFormat format, VkImageUsageFlags usage, const char* name)
	{
		auto image = std::make_shared<Image>();
		image->Device = &m_DeviceOwner;
		image->Bindless = &m_Bindless;
		image->Width = width;
		image->Height = height;
		image->Format = format;
		VkImageCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		info.imageType = VK_IMAGE_TYPE_2D;
		info.format = format;
		info.extent = { width, height, 1 };
		info.mipLevels = levels;
		info.arrayLayers = 1;
		info.samples = VK_SAMPLE_COUNT_1_BIT;
		info.tiling = VK_IMAGE_TILING_OPTIMAL;
		info.usage = usage;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		image->Handle = m_DeviceOwner.GetMemory().CreateImage(info, true, image->Allocation);
		const auto device = m_DeviceOwner.Get();
		VkImageViewCreateInfo view{};
		view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		view.image = image->Handle;
		view.viewType = VK_IMAGE_VIEW_TYPE_2D;
		view.format = format;
		view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 };
		CheckVulkanResult(vkCreateImageView(device, &view, nullptr, &image->View), (std::string("vkCreateImageView (") + name + ")").c_str());
		for (std::uint32_t level = 0; level < levels; ++level)
		{
			view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1 };
			VkImageView levelView = VK_NULL_HANDLE;
			CheckVulkanResult(vkCreateImageView(device, &view, nullptr, &levelView),
				(std::string("vkCreateImageView (") + name + " level)").c_str());
			image->Levels.push_back(levelView);
		}
		image->Layouts.assign(levels, VK_IMAGE_LAYOUT_UNDEFINED);
		image->Element = m_Bindless.BindView(image->View, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		return image;
	}

	void VulkanEnvironment::Transition(VkCommandBuffer commands, Image& image, VkImageLayout layout,
		VkPipelineStageFlags2KHR stages, VkAccessFlags2KHR access, std::uint32_t firstLevel, std::uint32_t levelCount) const
	{
		// These maps change rarely, so every barrier waits for all earlier work.
		std::vector<VkImageMemoryBarrier2KHR> barriers;
		for (std::uint32_t level = firstLevel; level < firstLevel + levelCount; ++level)
		{
			VkImageMemoryBarrier2KHR barrier{};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
			barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
			barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT_KHR;
			barrier.dstStageMask = stages;
			barrier.dstAccessMask = access;
			// A level rendered or copied whole is discarded first.
			barrier.oldLayout = layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ? VK_IMAGE_LAYOUT_UNDEFINED : image.Layouts[level];
			barrier.newLayout = layout;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image.Handle;
			barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1 };
			barriers.push_back(barrier);
			image.Layouts[level] = layout;
		}
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
		dependency.pImageMemoryBarriers = barriers.data();
		m_DeviceOwner.GetCommands().PipelineBarrier2(commands, &dependency);
	}

	void VulkanEnvironment::Render(VkCommandBuffer commands, Image& target, std::uint32_t level,
		const VulkanFullscreenPipeline& pipeline, VkDescriptorSet bindless, std::span<const std::byte> constants) const
	{
		Transition(commands, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR,
			VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT_KHR, level, 1);
		const VkExtent2D extent{ std::max(target.Width >> level, 1u), std::max(target.Height >> level, 1u) };
		VkRenderingAttachmentInfoKHR attachment{};
		attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
		attachment.imageView = target.Levels[level];
		attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		VkRenderingInfoKHR info{};
		info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
		info.renderArea.extent = extent;
		info.layerCount = 1;
		info.colorAttachmentCount = 1;
		info.pColorAttachments = &attachment;
		const auto& vk = m_DeviceOwner.GetCommands();
		vk.BeginRendering(commands, &info);
		const VkViewport viewport{ 0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f };
		const VkRect2D scissor{ { 0, 0 }, extent };
		vkCmdSetViewport(commands, 0, 1, &viewport);
		vkCmdSetScissor(commands, 0, 1, &scissor);
		pipeline.Record(commands, bindless, constants);
		vk.EndRendering(commands);
	}

	void VulkanEnvironment::Downsample(VkCommandBuffer commands, Image& image) const
	{
		const auto levels = static_cast<std::uint32_t>(image.Levels.size());
		for (std::uint32_t level = 1; level < levels; ++level)
		{
			Transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT_KHR,
				VK_ACCESS_2_TRANSFER_READ_BIT_KHR, level - 1, 1);
			Transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_BLIT_BIT_KHR,
				VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, level, 1);
			VkImageBlit blit{};
			blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1 };
			blit.srcOffsets[1] = { static_cast<std::int32_t>(std::max(image.Width >> (level - 1), 1u)),
				static_cast<std::int32_t>(std::max(image.Height >> (level - 1), 1u)), 1 };
			blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
			blit.dstOffsets[1] = { static_cast<std::int32_t>(std::max(image.Width >> level, 1u)),
				static_cast<std::int32_t>(std::max(image.Height >> level, 1u)), 1 };
			vkCmdBlitImage(commands, image.Handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.Handle,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
		}
	}

	void VulkanEnvironment::UploadPhoto(VkCommandBuffer commands, const SkyImage& photo, Slot& slot)
	{
		constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
			VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		auto image = CreateImage(photo.Width, photo.Height, LevelsFor(photo.Width, photo.Height), RadianceFormat, usage,
			"sky photograph");
		const auto bytes = std::as_bytes(std::span(photo.Pixels));
		auto staging = std::make_shared<VulkanBuffer>(m_DeviceOwner, bytes.size(),
			VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VulkanBuffer::Mapping::Persistent);
		std::memcpy(staging->GetMapped(), bytes.data(), bytes.size());
		Transition(commands, *image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, 0, 1);
		VkBufferImageCopy region{};
		region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		region.imageExtent = { photo.Width, photo.Height, 1 };
		vkCmdCopyBufferToImage(commands, staging->Get(), image->Handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
		Downsample(commands, *image);
		Transition(commands, *image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, 0, static_cast<std::uint32_t>(image->Levels.size()));
		// The copy reads the staging buffer until this frame completes, which the slot's next use waits for;
		// frames already submitted may still sample the previous photograph (R3).
		slot.Staging = std::move(staging);
		if (m_Photo)
			m_Timeline.Retire(std::move(m_Photo));
		m_Photo = std::move(image);
	}

	void VulkanEnvironment::Record(VkCommandBuffer commands, std::size_t slotIndex, VkDescriptorSet bindless,
		const Inputs& inputs)
	{
		auto& slot = m_Slots.at(slotIndex);
		// The slot's previous frame has completed.
		slot.Staging.reset();
		const auto& pipelines = *m_Pipelines;
		if (inputs.Photo && inputs.Photo != m_PhotoSource)
		{
			UploadPhoto(commands, *inputs.Photo, slot);
			m_PhotoSource = inputs.Photo;
		}
		if (!m_TableBuilt)
		{
			const TableConstants table{ static_cast<float>(TableSize), static_cast<float>(TableSize), TableSamples, 0.0f };
			Render(commands, *m_Table, 0, *pipelines.Table, bindless, std::as_bytes(std::span(&table, 1)));
			Transition(commands, *m_Table, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
				VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, 0, 1);
			m_TableBuilt = true;
		}

		if (slot.Ready && slot.BuiltPipelines == m_PipelineGeneration && SameInputs(slot.Built, inputs))
			return;

		EnvironmentConstants constants{};
		constants.Sun = { inputs.Sun.X, inputs.Sun.Y, inputs.Sun.Z, inputs.SunIlluminance };
		constants.SunColor = { inputs.SunColor.X, inputs.SunColor.Y, inputs.SunColor.Z, 0.0f };
		const auto source = [&](std::uint32_t element, float scale, float cap, float roughness)
		{
			constants.Source = { std::bit_cast<float>(element), scale, cap, roughness };
		};
		if (inputs.Photo)
		{
			// The photograph's sun is left out of the maps: the scene's sun lights with it.
			source(m_Photo->Element, inputs.PhotoScale, inputs.Photo->ClampLuminance * inputs.PhotoScale, 0.0f);
			constants.Rotation = { inputs.RotationCos, inputs.RotationSin, 0.0f, 0.0f };
		}
		else
		{
			// The computed sky, for this sun, then its mip chain for the filtered samples below.
			constants.Target = { static_cast<float>(AtmosphereWidth), static_cast<float>(AtmosphereWidth / 2), 0.0f, 0.0f };
			Render(commands, *slot.Atmosphere, 0, *pipelines.Atmosphere, bindless, std::as_bytes(std::span(&constants, 1)));
			Downsample(commands, *slot.Atmosphere);
			Transition(commands, *slot.Atmosphere, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, 0,
				static_cast<std::uint32_t>(slot.Atmosphere->Levels.size()));
			source(slot.Atmosphere->Element, 1.0f, 0.0f, 0.0f);
			constants.Rotation = { 1.0f, 0.0f, 0.0f, 0.0f };
		}

		// The reflection map, one roughness per level, then the diffuse map.
		for (std::uint32_t level = 0; level < SpecularLevels; ++level)
		{
			constants.Source.W = static_cast<float>(level) / static_cast<float>(SpecularLevels - 1);
			constants.Rotation.Z = SpecularSamples;
			constants.Target = { static_cast<float>(std::max(SpecularWidth >> level, 1u)),
				static_cast<float>(std::max((SpecularWidth / 2) >> level, 1u)), 0.0f, 0.0f };
			Render(commands, *slot.Specular, level, *pipelines.Specular, bindless, std::as_bytes(std::span(&constants, 1)));
		}
		constants.Source.W = 1.0f;
		constants.Rotation.Z = DiffuseSamples;
		constants.Target = { static_cast<float>(DiffuseWidth), static_cast<float>(DiffuseWidth / 2), 0.0f, 0.0f };
		Render(commands, *slot.Diffuse, 0, *pipelines.Diffuse, bindless, std::as_bytes(std::span(&constants, 1)));
		Transition(commands, *slot.Specular, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, 0, SpecularLevels);
		Transition(commands, *slot.Diffuse, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR, 0, 1);
		slot.Built = inputs;
		slot.BuiltPipelines = m_PipelineGeneration;
		slot.Ready = true;
	}

	VulkanEnvironment::Maps VulkanEnvironment::GetShadingMaps(std::size_t slotIndex) const noexcept
	{
		const auto& slot = m_Slots[slotIndex];
		Maps maps;
		maps.Specular = slot.Specular->Element;
		maps.Diffuse = slot.Diffuse->Element;
		maps.Table = m_Table->Element;
		return maps;
	}

	VulkanEnvironment::Maps VulkanEnvironment::GetMaps(std::size_t slotIndex) const noexcept
	{
		const auto& slot = m_Slots[slotIndex];
		if (!slot.Ready)
			return {};
		Maps maps;
		maps.Specular = slot.Specular->Element;
		maps.Diffuse = slot.Diffuse->Element;
		maps.Table = m_Table->Element;
		const bool photo = slot.Built.Photo != nullptr;
		maps.Sky = photo ? m_Photo->Element : slot.Atmosphere->Element;
		maps.SkyScale = photo ? slot.Built.PhotoScale : 1.0f;
		return maps;
	}
}
