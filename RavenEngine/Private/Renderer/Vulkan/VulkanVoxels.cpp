#include "Renderer/Vulkan/VulkanVoxels.hpp"

#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		// What Voxelize.vert.hlsl writes and Voxelize.frag.hlsl reads (Raven/Voxels.hlsli, RavenVoxelizeVarying).
		std::vector<ShaderStageVariable> VoxelizeStageVariables()
		{
			return { { 0, 3 }, { 1, 2 }, { 6, 1, true }, { 7, 1, true }, { 10, 3 }, { 11, 1, true } };
		}

		// Every level's two images at set 3 (Raven/Voxels.hlsli).
		std::vector<ShaderImageBinding> VoxelImages()
		{
			using Kind = ShaderImageBinding::Kind;
			using Format = ShaderImageBinding::Format;
			std::vector<ShaderImageBinding> images;
			for (std::uint32_t level = 0; level < VulkanVoxels::Levels; ++level)
			{
				images.push_back({ RAVEN_VOXEL_SET, RAVEN_VOXEL_ALBEDO + level, Kind::StorageVolume, 1, Format::R32ui });
				images.push_back({ RAVEN_VOXEL_SET, RAVEN_VOXEL_EMISSION + level, Kind::StorageVolume, 1, Format::R32ui });
			}
			return images;
		}

		std::span<const ShaderStageVariable> VoxelizeVertexInputs()
		{
			static const auto inputs = VulkanVoxels::GetVoxelizeVertexInterface().Inputs;
			return inputs;
		}

		constexpr VkImageSubresourceRange ColorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	}

	struct VulkanVoxels::ViewPipeline
	{
		explicit ViewPipeline(const VulkanDevice& device) : Handles(device) {}
		VulkanPipelineHandles Handles;
	};

	VulkanVoxels::VulkanVoxels(const VulkanDevice& device, VulkanFrameTimeline& timeline, bool fragmentStores,
		VkDescriptorSetLayout bindlessLayout, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout,
		const Programs& programs)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get()), m_Available(fragmentStores),
		  m_BindlessLayout(bindlessLayout), m_FrameLayout(frameLayout), m_SceneLayout(sceneLayout)
	{
		static_assert(RAVEN_VOXEL_EMISSION >= RAVEN_VOXEL_ALBEDO + Levels, "each level has its own albedo binding");
		if (!m_Available)
			return;
		try
		{
			// Each level's colour, then each level's emitted light, as storage images for the fragment and compute
			// stages: the voxelize pass writes them, the view and GI's passes read them.
			std::array<VkDescriptorSetLayoutBinding, Levels * 2> bindings{};
			for (std::uint32_t level = 0; level < Levels; ++level)
			{
				bindings[level] = { RAVEN_VOXEL_ALBEDO + level, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
					VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
				bindings[Levels + level] = { RAVEN_VOXEL_EMISSION + level, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
					VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
			}
			VkDescriptorSetLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layout.bindingCount = static_cast<std::uint32_t>(bindings.size());
			layout.pBindings = bindings.data();
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_Layout), m_Layout,
				"vkCreateDescriptorSetLayout (voxels)");

			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, static_cast<std::uint32_t>(bindings.size()) };
			VkDescriptorPoolCreateInfo pool{};
			pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			pool.maxSets = 1;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &size;
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_Pool), m_Pool,
				"vkCreateDescriptorPool (voxels)");
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = 1;
			allocation.pSetLayouts = &m_Layout;
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, &m_Set), "vkAllocateDescriptorSets (voxels)");

			// One set for every frame: the images never move, and frames on the one queue use them in order.
			std::array<VkDescriptorImageInfo, Levels * 2> infos{};
			std::array<VkWriteDescriptorSet, Levels * 2> writes{};
			for (std::uint32_t level = 0; level < Levels; ++level)
			{
				auto& images = m_Levels[level];
				CreateImage(images.Albedo, AlbedoFormat, "voxel colour");
				CreateImage(images.Emission, EmissionFormat, "voxel light");
				infos[level] = { VK_NULL_HANDLE, images.Albedo.View, VK_IMAGE_LAYOUT_GENERAL };
				infos[Levels + level] = { VK_NULL_HANDLE, images.Emission.View, VK_IMAGE_LAYOUT_GENERAL };
			}
			for (std::size_t index = 0; index < writes.size(); ++index)
			{
				writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[index].dstSet = m_Set;
				writes[index].dstBinding = bindings[index].binding;
				writes[index].descriptorCount = 1;
				writes[index].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				writes[index].pImageInfo = &infos[index];
			}
			vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
			ReplacePipelines(programs);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanVoxels::~VulkanVoxels()
	{
		Destroy();
	}

	void VulkanVoxels::Destroy() noexcept
	{
		m_View.reset();
		m_Pipelines.reset();
		const auto& memory = m_DeviceOwner.GetMemory();
		for (auto& level : m_Levels)
			for (auto* image : { &level.Albedo, &level.Emission })
			{
				if (image->View != VK_NULL_HANDLE)
					vkDestroyImageView(m_Device, image->View, nullptr);
				if (image->Handle != VK_NULL_HANDLE)
					memory.DestroyImage(image->Handle, image->Allocation);
				*image = {};
			}
		if (m_Pool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Pool, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_Layout, nullptr);
		m_Pool = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
		m_Set = VK_NULL_HANDLE;
	}

	void VulkanVoxels::CreateImage(Image& image, VkFormat format, const char* name)
	{
		VkImageCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		info.imageType = VK_IMAGE_TYPE_3D;
		info.format = format;
		info.extent = { Resolution, Resolution, Resolution };
		info.mipLevels = 1;
		info.arrayLayers = 1;
		info.samples = VK_SAMPLE_COUNT_1_BIT;
		info.tiling = VK_IMAGE_TILING_OPTIMAL;
		info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		image.Handle = m_DeviceOwner.GetMemory().CreateImage(info, false, image.Allocation);
		VkImageViewCreateInfo view{};
		view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		view.image = image.Handle;
		view.viewType = VK_IMAGE_VIEW_TYPE_3D;
		view.format = format;
		view.subresourceRange = ColorRange;
		CheckCreation(vkCreateImageView(m_Device, &view, nullptr, &image.View), image.View,
			(std::string("vkCreateImageView (") + name + ")").c_str());
	}

	ShaderInterface VulkanVoxels::GetVoxelizeVertexInterface()
	{
		auto result = LitVertexInterface();
		result.Inputs = { { 0, 3 }, { 1, 3 }, { 3, 2 } };
		result.Outputs = VoxelizeStageVariables();
		result.PushConstantOffsets = { offsetof(VoxelizeConstants, Axis), offsetof(VoxelizeConstants, Level),
			offsetof(VoxelizeConstants, Padding), offsetof(VoxelizeConstants, Origin) };
		return result;
	}

	ShaderInterface VulkanVoxels::GetVoxelizeFragmentInterface()
	{
		auto result = LitFragmentInterface();
		result.Inputs = VoxelizeStageVariables();
		result.Outputs.clear();
		for (auto& image : VoxelImages())
			result.Images.push_back(image);
		return result;
	}

	ShaderInterface VulkanVoxels::GetViewFragmentInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Fragment;
		result.Outputs = { { 0, 4 }, { 1, 2 } };
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		result.Images = VoxelImages();
		result.PushConstantOffsets = { offsetof(ViewConstants, ClipToWorld), offsetof(ViewConstants, Placements) };
		return result;
	}

	void VulkanVoxels::ReplacePipelines(const Programs& programs)
	{
		if (!m_Available)
			return;
		if (!programs.VoxelizeVertex.empty() || !programs.VoxelizeFragment.empty())
		{
			if (programs.VoxelizeVertex.empty() || programs.VoxelizeFragment.empty())
				throw std::invalid_argument("The voxelize pipelines are built from both their programs");
			VulkanColorPipeline::Desc desc;
			desc.PipelineMode = VulkanColorPipeline::Mode::Voxelize;
			desc.TextureLayout = m_BindlessLayout;
			desc.FrameLayout = m_FrameLayout;
			desc.SceneLayout = m_SceneLayout;
			desc.VoxelLayout = m_Layout;
			desc.VertexConstantBytes = sizeof(VoxelizeConstants);
			desc.VertexWords = programs.VoxelizeVertex;
			desc.FragmentWords = programs.VoxelizeFragment;
			desc.VertexInputs = VoxelizeVertexInputs();
			auto next = std::make_shared<Pipelines>();
			next->Voxelize = std::make_shared<const VulkanColorPipeline>(m_DeviceOwner, desc);
			desc.Cutout = true;
			next->VoxelizeCutout = std::make_shared<const VulkanColorPipeline>(m_DeviceOwner, desc);
			if (m_Pipelines)
				m_Timeline.Retire(std::move(m_Pipelines));
			m_Pipelines = std::move(next);
		}
		if (!programs.ViewVertex.empty())
			m_ViewVertex.assign(programs.ViewVertex.begin(), programs.ViewVertex.end());
		if (!programs.ViewFragment.empty())
			m_ViewFragment.assign(programs.ViewFragment.begin(), programs.ViewFragment.end());
		if (!programs.ViewVertex.empty() || !programs.ViewFragment.empty())
			BuildViewPipeline();
	}

	void VulkanVoxels::UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth)
	{
		const std::array<VkFormat, 3> formats{ color, motion, depth };
		if (!m_Available || formats == m_SceneFormats)
			return;
		m_SceneFormats = formats;
		BuildViewPipeline();
	}

	void VulkanVoxels::BuildViewPipeline()
	{
		if (m_SceneFormats[2] == VK_FORMAT_UNDEFINED || m_ViewVertex.empty() || m_ViewFragment.empty())
			return;
		auto next = std::make_shared<ViewPipeline>(m_DeviceOwner);
		// Set 2 is the scene's layout only so that the voxels stay at set 3, as in the voxelize pipelines.
		const std::array<VkDescriptorSetLayout, 4> sets{ m_BindlessLayout, m_FrameLayout, m_SceneLayout, m_Layout };
		const VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ViewConstants) };
		next->Handles.Layout = CreatePipelineLayout(m_DeviceOwner, sets, std::span(&range, 1), "voxel view");
		const std::array<VkFormat, 2> colors{ m_SceneFormats[0], m_SceneFormats[1] };
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ WriteColor(),
			WriteColor(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT) };
		GraphicsPipelineDesc pipeline;
		pipeline.Label = "voxel view";
		pipeline.Layout = next->Handles.Layout;
		pipeline.VertexWords = m_ViewVertex;
		pipeline.FragmentWords = m_ViewFragment;
		pipeline.ColorFormats = colors;
		pipeline.ColorWrites = writes;
		// The view's own depth replaces the scene's: every pixel is written, nearest voxel or far plane.
		pipeline.DepthFormat = m_SceneFormats[2];
		pipeline.DepthTest = true;
		pipeline.DepthWrite = true;
		pipeline.DepthCompare = VK_COMPARE_OP_ALWAYS;
		next->Handles.Pipeline = CreateGraphicsPipeline(m_DeviceOwner, pipeline);
		if (m_View)
			m_Timeline.Retire(std::move(m_View));
		m_View = std::move(next);
	}

	float VulkanVoxels::VoxelSize(std::uint32_t level) noexcept
	{
		return FinestSize * static_cast<float>(1u << level);
	}

	Vec3 VulkanVoxels::PlaceLevel(std::uint32_t level, const Vec3& camera, const Vec3& forward) const noexcept
	{
		const float size = VoxelSize(level);
		const float half = 0.5f * static_cast<float>(Resolution) * size;
		const float step = static_cast<float>(Step) * size;
		const float ahead = 0.5f * half;
		const Vec3 focus{ camera.X + forward.X * ahead, camera.Y + forward.Y * ahead, camera.Z + forward.Z * ahead };
		const auto& current = m_Levels[level];
		const auto within = [&](float corner, float position) { return std::abs(corner + half - position) <= step; };
		if (current.Filled && within(current.Origin.X, focus.X) && within(current.Origin.Y, focus.Y) &&
			within(current.Origin.Z, focus.Z))
			return current.Origin;
		const auto place = [&](float position) { return std::round((position - half) / step) * step; };
		return { place(focus.X), place(focus.Y), place(focus.Z) };
	}

	void VulkanVoxels::MarkChanges(const VulkanGpuScene::Changes& changes)
	{
		++m_Changes;
		for (std::uint32_t index = 0; index < Levels; ++index)
		{
			auto& level = m_Levels[index];
			if (level.StaleSince != 0)
				continue;
			bool reached = changes.All;
			const float extent = static_cast<float>(Resolution) * VoxelSize(index);
			for (std::size_t bound = 0; !reached && bound < changes.Bounds.size(); ++bound)
			{
				const auto& box = changes.Bounds[bound];
				reached = box.Max.X >= level.Origin.X && box.Min.X <= level.Origin.X + extent &&
					box.Max.Y >= level.Origin.Y && box.Min.Y <= level.Origin.Y + extent &&
					box.Max.Z >= level.Origin.Z && box.Min.Z <= level.Origin.Z + extent;
			}
			if (reached)
				level.StaleSince = m_Changes;
		}
	}

	std::optional<VulkanVoxels::Selection> VulkanVoxels::Select(const Vec3& camera, const Vec3& forward) const
	{
		if (!m_Available)
			return std::nullopt;
		// The level stale longest goes first; among equals, the finest. A level the camera left is stale from now.
		std::optional<Selection> chosen;
		std::uint64_t oldest = 0;
		for (std::uint32_t index = 0; index < Levels; ++index)
		{
			const auto& level = m_Levels[index];
			const auto origin = PlaceLevel(index, camera, forward);
			const bool moved = origin.X != level.Origin.X || origin.Y != level.Origin.Y || origin.Z != level.Origin.Z;
			const std::uint64_t since = level.StaleSince != 0 ? level.StaleSince : moved ? m_Changes : 0;
			if (since != 0 && (!chosen || since < oldest))
			{
				chosen = Selection{ index, origin };
				oldest = since;
			}
		}
		return chosen;
	}

	void VulkanVoxels::Submitted(const Selection& selection) noexcept
	{
		auto& level = m_Levels.at(selection.Level);
		level.Origin = selection.Origin;
		level.Filled = true;
		level.StaleSince = 0;
	}

	std::array<Vec4, 6> VulkanVoxels::GetCullPlanes(const Selection& selection) const noexcept
	{
		const auto& low = selection.Origin;
		const float extent = static_cast<float>(Resolution) * VoxelSize(selection.Level);
		return { Vec4{ 1.0f, 0.0f, 0.0f, -low.X }, Vec4{ -1.0f, 0.0f, 0.0f, low.X + extent },
			Vec4{ 0.0f, 1.0f, 0.0f, -low.Y }, Vec4{ 0.0f, -1.0f, 0.0f, low.Y + extent },
			Vec4{ 0.0f, 0.0f, 1.0f, -low.Z }, Vec4{ 0.0f, 0.0f, -1.0f, low.Z + extent } };
	}

	std::array<Vec4, VulkanVoxels::Levels> VulkanVoxels::GetLevels(const std::optional<Selection>& selection) const noexcept
	{
		std::array<Vec4, Levels> levels{};
		for (std::uint32_t index = 0; index < Levels; ++index)
		{
			const auto& level = m_Levels[index];
			if (selection && selection->Level == index)
				levels[index] = { selection->Origin.X, selection->Origin.Y, selection->Origin.Z, VoxelSize(index) };
			else if (level.Filled)
				levels[index] = { level.Origin.X, level.Origin.Y, level.Origin.Z, VoxelSize(index) };
		}
		return levels;
	}

	const VulkanColorPipeline* VulkanVoxels::GetVoxelizePipeline(bool cutout) const noexcept
	{
		if (!m_Pipelines)
			return nullptr;
		return cutout ? m_Pipelines->VoxelizeCutout.get() : m_Pipelines->Voxelize.get();
	}

	void VulkanVoxels::RecordFirstUse(VkCommandBuffer commands) const
	{
		if (!m_FirstUse)
			return;
		m_FirstUse = false;
		const auto& vk = m_DeviceOwner.GetCommands();
		std::array<VkImageMemoryBarrier2KHR, Levels * 2> barriers{};
		for (std::uint32_t level = 0; level < Levels; ++level)
			for (std::uint32_t kind = 0; kind < 2; ++kind)
			{
				auto& barrier = barriers[level * 2 + kind];
				barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
				barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR;
				barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR;
				barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.image = kind == 0 ? m_Levels[level].Albedo.Handle : m_Levels[level].Emission.Handle;
				barrier.subresourceRange = ColorRange;
			}
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
		dependency.pImageMemoryBarriers = barriers.data();
		vk.PipelineBarrier2(commands, &dependency);
		const VkClearColorValue empty{};
		for (const auto& barrier : barriers)
			vkCmdClearColorImage(commands, barrier.image, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR);
	}

	void VulkanVoxels::RecordVoxelize(VkCommandBuffer commands, const Selection& selection, const DrawAxis& drawAxis) const
	{
		if (!m_Available || !m_Pipelines)
			return;
		RecordFirstUse(commands);
		const auto& vk = m_DeviceOwner.GetCommands();
		const auto& level = m_Levels.at(selection.Level);
		// Earlier frames' reads and writes of the level finish before it is cleared, and the clear before it is drawn.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		const VkClearColorValue empty{};
		vkCmdClearColorImage(commands, level.Albedo.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
		vkCmdClearColorImage(commands, level.Emission.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
		// The voxelize program's atomics read and write.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR);

		// One pixel per voxel across the level's square, and nothing attached.
		VkRenderingInfoKHR rendering{};
		rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
		rendering.renderArea = { { 0, 0 }, { Resolution, Resolution } };
		rendering.layerCount = 1;
		vk.BeginRendering(commands, &rendering);
		const VkViewport viewport{ 0.0f, 0.0f, static_cast<float>(Resolution), static_cast<float>(Resolution), 0.0f, 1.0f };
		const VkRect2D scissor{ { 0, 0 }, { Resolution, Resolution } };
		vkCmdSetViewport(commands, 0, 1, &viewport);
		vkCmdSetScissor(commands, 0, 1, &scissor);
		// Both voxelize pipelines share the layout, so the set and the constants stay while RecordDraw binds them.
		const auto& pipeline = *m_Pipelines->Voxelize;
		pipeline.BindVoxels(commands, m_Set);
		const float size = VoxelSize(selection.Level);
		for (std::uint32_t axis = 0; axis < 3; ++axis)
		{
			const VoxelizeConstants constants{ axis, selection.Level, {},
				{ selection.Origin.X, selection.Origin.Y, selection.Origin.Z, size } };
			pipeline.PushVertexConstants(commands, std::as_bytes(std::span(&constants, 1)));
			drawAxis(axis);
		}
		vk.EndRendering(commands);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR);
	}

	void VulkanVoxels::RecordView(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
		const ViewConstants& constants) const
	{
		if (!m_Available || !m_View)
			return;
		const auto layout = m_View->Handles.Layout;
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_View->Handles.Pipeline);
		const std::array<VkDescriptorSet, 2> sets{ bindless, frame };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets.data(), 0, nullptr);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 3, 1, &m_Set, 0, nullptr);
		vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
		vkCmdDraw(commands, 3, 1, 0, 0);
	}
}
