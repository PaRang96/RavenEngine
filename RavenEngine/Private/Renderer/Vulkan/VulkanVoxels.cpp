#include "Renderer/Vulkan/VulkanVoxels.hpp"

#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"

#include <algorithm>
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
			return { { 0, 3 }, { 1, 2 }, { 6, 1, true }, { 7, 1, true }, { 10, 3 }, { 11, 1, true }, { 12, 2, true },
				{ 13, 3, true } };
		}

		std::span<const ShaderStageVariable> VoxelizeVertexInputs()
		{
			static const auto inputs = VulkanVoxels::GetVoxelizeVertexInterface().Inputs;
			return inputs;
		}

		constexpr VkImageSubresourceRange ColorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		// A cell box corner packed 8 bits an axis (Raven/Voxels.hlsli, RavenUnpackVoxelCells).
		std::uint32_t PackCells(const std::array<std::uint32_t, 3>& cells) noexcept
		{
			return cells[0] | (cells[1] << 8) | (cells[2] << 16);
		}

		float Axis(const Vec3& value, std::size_t axis) noexcept
		{
			return axis == 0 ? value.X : axis == 1 ? value.Y : value.Z;
		}

		void SetAxis(Vec3& value, std::size_t axis, float component) noexcept
		{
			(axis == 0 ? value.X : axis == 1 ? value.Y : value.Z) = component;
		}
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
		static_assert(RAVEN_VOXEL_BLOCKS >= RAVEN_VOXEL_EMISSION + Levels, "each level has its own emission binding");
		static_assert(RAVEN_VOXEL_STEP % RAVEN_VOXEL_BLOCK == 0 && Resolution % RAVEN_VOXEL_BLOCK == 0 &&
			(1u << RAVEN_VOXEL_BLOCK_SHIFT) == RAVEN_VOXEL_BLOCK, "a level's steps and fills keep whole blocks");
		if (!m_Available)
			return;
		try
		{
			// Each level's colour, then each level's emitted light, then each level's blocks, as storage images for the
			// fragment and compute stages: the voxelize pass writes them, the view and GI's passes read them.
			std::array<VkDescriptorSetLayoutBinding, Levels * 3> bindings{};
			for (std::uint32_t level = 0; level < Levels; ++level)
			{
				bindings[level] = { RAVEN_VOXEL_ALBEDO + level, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
					VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
				bindings[Levels + level] = { RAVEN_VOXEL_EMISSION + level, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
					VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
				bindings[2 * Levels + level] = { RAVEN_VOXEL_BLOCKS + level, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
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
			std::array<VkDescriptorImageInfo, Levels * 3> infos{};
			std::array<VkWriteDescriptorSet, Levels * 3> writes{};
			for (std::uint32_t level = 0; level < Levels; ++level)
			{
				auto& images = m_Levels[level];
				CreateImage(images.Albedo, AlbedoFormat, Resolution, "voxel colour");
				CreateImage(images.Emission, EmissionFormat, Resolution, "voxel light");
				CreateImage(images.Blocks, AlbedoFormat, Resolution / RAVEN_VOXEL_BLOCK, "voxel blocks");
				infos[level] = { VK_NULL_HANDLE, images.Albedo.View, VK_IMAGE_LAYOUT_GENERAL };
				infos[Levels + level] = { VK_NULL_HANDLE, images.Emission.View, VK_IMAGE_LAYOUT_GENERAL };
				infos[2 * Levels + level] = { VK_NULL_HANDLE, images.Blocks.View, VK_IMAGE_LAYOUT_GENERAL };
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
			m_Zeros = std::make_unique<VulkanBuffer>(device, VkDeviceSize{ Resolution } * Resolution * Resolution *
				sizeof(std::uint32_t), VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VulkanBuffer::Mapping::DeviceLocal);
			VulkanPipelineSwaps::Apply([&](VulkanPipelineSwaps& swaps) { PreparePipelines(programs, swaps); });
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
		m_Zeros.reset();
		const auto& memory = m_DeviceOwner.GetMemory();
		for (auto& level : m_Levels)
			for (auto* image : { &level.Albedo, &level.Emission, &level.Blocks })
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

	void VulkanVoxels::CreateImage(Image& image, VkFormat format, std::uint32_t extent, const char* name)
	{
		VkImageCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		info.imageType = VK_IMAGE_TYPE_3D;
		info.format = format;
		info.extent = { extent, extent, extent };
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

	std::vector<ShaderImageBinding> VulkanVoxels::GetSetImages()
	{
		using Kind = ShaderImageBinding::Kind;
		using Format = ShaderImageBinding::Format;
		std::vector<ShaderImageBinding> images;
		for (std::uint32_t level = 0; level < Levels; ++level)
			for (const std::uint32_t first : { RAVEN_VOXEL_ALBEDO, RAVEN_VOXEL_EMISSION, RAVEN_VOXEL_BLOCKS })
				images.push_back({ RAVEN_VOXEL_SET, first + level, Kind::StorageVolume, 1, Format::R32ui });
		return images;
	}

	ShaderInterface VulkanVoxels::GetVoxelizeVertexInterface()
	{
		auto result = LitVertexInterface();
		result.Inputs = { { 0, 3 }, { 1, 3 }, { 3, 2 } };
		result.Outputs = VoxelizeStageVariables();
		result.PushConstantOffsets = { offsetof(VoxelizeConstants, Axis), offsetof(VoxelizeConstants, Level),
			offsetof(VoxelizeConstants, Region), offsetof(VoxelizeConstants, Origin) };
		return result;
	}

	ShaderInterface VulkanVoxels::GetVoxelizeFragmentInterface()
	{
		auto result = LitFragmentInterface();
		result.Inputs = VoxelizeStageVariables();
		result.Outputs.clear();
		for (auto& image : GetSetImages())
			result.Images.push_back(image);
		return result;
	}

	ShaderInterface VulkanVoxels::GetViewFragmentInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Fragment;
		result.Outputs = { { 0, 4 }, { 1, 2 } };
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		result.Images = GetSetImages();
		result.PushConstantOffsets = { offsetof(ViewConstants, ClipToWorld) };
		return result;
	}

	void VulkanVoxels::PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps)
	{
		if (!m_Available)
			return;
		std::shared_ptr<Pipelines> voxelize;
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
			voxelize = std::make_shared<Pipelines>();
			voxelize->Voxelize = std::make_shared<const VulkanColorPipeline>(m_DeviceOwner, desc);
			desc.Cutout = true;
			voxelize->VoxelizeCutout = std::make_shared<const VulkanColorPipeline>(m_DeviceOwner, desc);
		}
		auto view = PrepareView(programs.ViewVertex, programs.ViewFragment);
		swaps.Add([this, nextVoxelize = std::move(voxelize), nextView = std::move(view)]() mutable
		{
			if (nextVoxelize)
			{
				if (m_Pipelines)
					m_Timeline.Retire(std::move(m_Pipelines));
				m_Pipelines = std::move(nextVoxelize);
			}
			if (nextView)
				UseView(std::move(*nextView));
		});
	}

	void VulkanVoxels::UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth)
	{
		const std::array<VkFormat, 3> formats{ color, motion, depth };
		if (!m_Available || formats == m_SceneFormats)
			return;
		m_SceneFormats = formats;
		BuildViewPipeline();
	}


	std::optional<VulkanVoxels::PreparedView> VulkanVoxels::PrepareView(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment) const
	{
		if (vertex.empty() && fragment.empty())
			return std::nullopt;
		PreparedView view;
		view.Vertex = vertex.empty() ? m_ViewVertex : std::vector<std::uint32_t>(vertex.begin(), vertex.end());
		view.Fragment = fragment.empty() ? m_ViewFragment : std::vector<std::uint32_t>(fragment.begin(), fragment.end());
		view.Pipeline = CreateViewPipeline(view.Vertex, view.Fragment);
		return view;
	}

	void VulkanVoxels::UseView(PreparedView view) noexcept
	{
		m_ViewVertex = std::move(view.Vertex);
		m_ViewFragment = std::move(view.Fragment);
		if (!view.Pipeline)
			return;
		if (m_View)
			m_Timeline.Retire(std::move(m_View));
		m_View = std::move(view.Pipeline);
	}

	void VulkanVoxels::BuildViewPipeline()
	{
		UseView({ m_ViewVertex, m_ViewFragment, CreateViewPipeline(m_ViewVertex, m_ViewFragment) });
	}

	std::shared_ptr<const VulkanVoxels::ViewPipeline> VulkanVoxels::CreateViewPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment) const
	{
		if (m_SceneFormats[2] == VK_FORMAT_UNDEFINED || vertex.empty() || fragment.empty())
			return nullptr;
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
		pipeline.VertexWords = vertex;
		pipeline.FragmentWords = fragment;
		pipeline.ColorFormats = colors;
		pipeline.ColorWrites = writes;
		// The view's own depth replaces the scene's: every pixel is written, nearest voxel or far plane.
		pipeline.DepthFormat = m_SceneFormats[2];
		pipeline.DepthTest = true;
		pipeline.DepthWrite = true;
		pipeline.DepthCompare = VK_COMPARE_OP_ALWAYS;
		next->Handles.Pipeline = CreateGraphicsPipeline(m_DeviceOwner, pipeline);
		return next;
	}

	float VulkanVoxels::VoxelSize(std::uint32_t level) noexcept
	{
		return FinestSize * static_cast<float>(1u << level);
	}

	Vec3 VulkanVoxels::PlaceLevel(std::uint32_t level, const GlobalIlluminationView& view) const noexcept
	{
		const float size = VoxelSize(level);
		const float half = 0.5f * static_cast<float>(Resolution) * size;
		const float step = static_cast<float>(Step) * size;
		const Vec3 focus = view.Anchor(half);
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
			// An unfilled level's first fill takes every cell.
			if (!level.Filled || level.ChangedAll)
				continue;
			const float extent = static_cast<float>(Resolution) * VoxelSize(index);
			const Vec3 high{ level.Origin.X + extent, level.Origin.Y + extent, level.Origin.Z + extent };
			bool reached = changes.All;
			level.ChangedAll = changes.All;
			for (std::size_t bound = 0; !changes.All && bound < changes.Bounds.size(); ++bound)
			{
				const auto& box = changes.Bounds[bound];
				if (box.Max.X < level.Origin.X || box.Min.X > high.X || box.Max.Y < level.Origin.Y || box.Min.Y > high.Y ||
					box.Max.Z < level.Origin.Z || box.Min.Z > high.Z)
					continue;
				if (level.ChangedSince == 0 && !reached)
				{
					level.ChangedMin = box.Min;
					level.ChangedMax = box.Max;
				}
				else
				{
					level.ChangedMin = { std::min(level.ChangedMin.X, box.Min.X), std::min(level.ChangedMin.Y, box.Min.Y),
						std::min(level.ChangedMin.Z, box.Min.Z) };
					level.ChangedMax = { std::max(level.ChangedMax.X, box.Max.X), std::max(level.ChangedMax.Y, box.Max.Y),
						std::max(level.ChangedMax.Z, box.Max.Z) };
				}
				reached = true;
			}
			if (reached && level.ChangedSince == 0)
				level.ChangedSince = m_Changes;
		}
	}

	VulkanVoxels::Selection VulkanVoxels::MoveFill(std::uint32_t index, const Vec3& target) const noexcept
	{
		const auto& level = m_Levels[index];
		const float size = VoxelSize(index);
		Selection whole{ index, target, {}, { Resolution, Resolution, Resolution }, Selection::Kind::Whole };
		if (!level.Filled || level.ChangedAll)
			return whole;
		// The axis moved furthest first; each step leaves a level whose every cell is filled.
		std::size_t axis = 0;
		std::int64_t moved = 0;
		for (std::size_t candidate = 0; candidate < 3; ++candidate)
		{
			const auto cells = static_cast<std::int64_t>(std::llround((Axis(target, candidate) - Axis(level.Origin, candidate)) /
				size));
			if (std::abs(cells) > std::abs(moved))
			{
				axis = candidate;
				moved = cells;
			}
		}
		if (std::abs(moved) >= static_cast<std::int64_t>(Resolution))
			return whole;
		Selection slab{ index, level.Origin, {}, { Resolution, Resolution, Resolution }, Selection::Kind::Move };
		SetAxis(slab.Origin, axis, Axis(target, axis));
		const auto count = static_cast<std::uint32_t>(std::abs(moved));
		slab.Low[axis] = moved > 0 ? Resolution - count : 0;
		slab.High[axis] = moved > 0 ? Resolution : count;
		return slab;
	}

	std::optional<VulkanVoxels::Selection> VulkanVoxels::ChangeFill(std::uint32_t index) const noexcept
	{
		const auto& level = m_Levels[index];
		if (level.ChangedAll)
			return Selection{ index, level.Origin, {}, { Resolution, Resolution, Resolution }, Selection::Kind::Change };
		return BoxFill(index, level.ChangedMin, level.ChangedMax);
	}

	std::optional<VulkanVoxels::Selection> VulkanVoxels::BoxFill(std::uint32_t index, const Vec3& low, const Vec3& high) const
		noexcept
	{
		const auto& level = m_Levels[index];
		Selection fill{ index, level.Origin, {}, { Resolution, Resolution, Resolution }, Selection::Kind::Change };
		// The box widened to whole cells and one more on each side, which a surface on a cell's face can reach, then to
		// whole blocks (G7), which the level's corner keeps on the world's block grid.
		const float size = VoxelSize(index);
		const float block = static_cast<float>(RAVEN_VOXEL_BLOCK);
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			const float first = std::floor((std::floor((Axis(low, axis) - Axis(level.Origin, axis)) / size) - 1.0f) / block) * block;
			const float last = std::ceil((std::ceil((Axis(high, axis) - Axis(level.Origin, axis)) / size) + 1.0f) / block) * block;
			const float limit = static_cast<float>(Resolution);
			fill.Low[axis] = static_cast<std::uint32_t>(std::clamp(first, 0.0f, limit));
			fill.High[axis] = static_cast<std::uint32_t>(std::clamp(last, 0.0f, limit));
			if (fill.Low[axis] >= fill.High[axis])
				return std::nullopt;
		}
		return fill;
	}

	std::optional<VulkanVoxels::Selection> VulkanVoxels::SweepFill(std::uint32_t index, std::uint32_t cells) const noexcept
	{
		const auto& level = m_Levels[index];
		auto fill = BoxFill(index, level.SweepMin, level.SweepMax);
		if (!fill)
			return std::nullopt;
		const std::size_t axis = level.SweepAxis;
		// SweepNext lies on a cell boundary once a slab is filled; rounding keeps float error from repeating a layer.
		const float next = std::round((level.SweepNext - Axis(level.Origin, axis)) / VoxelSize(index));
		const auto from = std::max(fill->Low[axis],
			static_cast<std::uint32_t>(std::clamp(next, 0.0f, static_cast<float>(Resolution)))) / RAVEN_VOXEL_BLOCK *
			RAVEN_VOXEL_BLOCK;
		if (from >= fill->High[axis])
			return std::nullopt;
		// As many layers across the other two axes as the share allows, in whole blocks, at least one block.
		std::uint32_t across = 1;
		for (std::size_t other = 0; other < 3; ++other)
			if (other != axis)
				across *= fill->High[other] - fill->Low[other];
		const std::uint32_t layers = std::max<std::uint32_t>(RAVEN_VOXEL_BLOCK,
			cells / std::max(1u, across) / RAVEN_VOXEL_BLOCK * RAVEN_VOXEL_BLOCK);
		fill->Low[axis] = from;
		fill->High[axis] = std::min(fill->High[axis], from + layers);
		fill->Fill = Selection::Kind::Sweep;
		return fill;
	}

	std::optional<VulkanVoxels::Selection> VulkanVoxels::Select(const GlobalIlluminationView& view, std::uint32_t fillParts)
	{
		if (!m_Available)
			return std::nullopt;
		// The most cells one frame's fill takes; a whole level when the tier does not divide it.
		constexpr std::uint32_t levelCells = Resolution * Resolution * Resolution;
		const std::uint32_t fillCells = fillParts > 1 ? levelCells / fillParts : levelCells;
		// The fill waiting longest goes first; among equals, the finest level's, and its move before its changes.
		std::optional<Selection> chosen;
		std::uint64_t oldest = 0;
		const auto consider = [&](std::uint64_t since, const std::optional<Selection>& fill)
		{
			if (since != 0 && fill && (!chosen || since < oldest))
			{
				chosen = fill;
				oldest = since;
			}
		};
		for (std::uint32_t index = 0; index < Levels; ++index)
		{
			auto& level = m_Levels[index];
			const auto target = PlaceLevel(index, view);
			const bool moved = !level.Filled || target.X != level.Origin.X || target.Y != level.Origin.Y ||
				target.Z != level.Origin.Z;
			level.MoveSince = !moved ? 0 : level.MoveSince != 0 ? level.MoveSince : m_Changes;
			if (moved)
			{
				const auto fill = MoveFill(index, target);
				// A whole fill takes the changes and any sweep too.
				std::uint64_t since = level.MoveSince;
				if (fill.Fill == Selection::Kind::Whole && level.ChangedSince != 0)
					since = std::min(since, level.ChangedSince);
				if (fill.Fill == Selection::Kind::Whole && level.Sweeping)
					since = std::min(since, level.SweepSince);
				consider(since, fill);
				if (fill.Fill == Selection::Kind::Whole)
					continue;
			}
			if (level.Sweeping)
			{
				const auto slab = SweepFill(index, fillCells);
				// Past its box, or the level moved off it.
				level.Sweeping = slab.has_value();
				consider(level.SweepSince, slab);
			}
			if (level.ChangedSince != 0)
			{
				const auto fill = ChangeFill(index);
				if (!fill)
				{
					// The changes lie outside the level's cells.
					level.ChangedSince = 0;
					continue;
				}
				const std::uint32_t cells = (fill->High[0] - fill->Low[0]) * (fill->High[1] - fill->Low[1]) *
					(fill->High[2] - fill->Low[2]);
				if (cells <= fillCells)
					consider(level.ChangedSince, fill);
				else if (!level.Sweeping)
				{
					// Too large for one frame: the changes become a sweep across their box, along its longest axis,
					// across the ground first (X, then Z), where a flat scene's objects spread.
					const float extent = static_cast<float>(Resolution) * VoxelSize(index);
					level.Sweeping = true;
					level.SweepSince = level.ChangedSince;
					level.SweepMin = level.ChangedAll ? level.Origin : level.ChangedMin;
					level.SweepMax = level.ChangedAll ? Vec3{ level.Origin.X + extent, level.Origin.Y + extent,
						level.Origin.Z + extent } : level.ChangedMax;
					std::uint32_t axis = 0;
					for (const std::uint32_t candidate : { 2u, 1u })
						if (fill->High[candidate] - fill->Low[candidate] > fill->High[axis] - fill->Low[axis])
							axis = candidate;
					level.SweepAxis = axis;
					level.SweepNext = Axis(level.SweepMin, axis) - VoxelSize(index);
					level.ChangedSince = 0;
					level.ChangedAll = false;
					consider(level.SweepSince, SweepFill(index, fillCells));
				}
				// Otherwise they wait for the running sweep to finish.
			}
		}
		return chosen;
	}

	void VulkanVoxels::Submitted(const Selection& selection) noexcept
	{
		auto& level = m_Levels.at(selection.Level);
		level.Origin = selection.Origin;
		level.Filled = true;
		if (selection.Fill == Selection::Kind::Sweep)
		{
			// The next slab starts where this one ended.
			level.SweepNext = Axis(selection.Origin, level.SweepAxis) +
				static_cast<float>(selection.High[level.SweepAxis]) * VoxelSize(selection.Level);
			return;
		}
		// A whole fill covers any sweep.
		if (selection.Fill == Selection::Kind::Whole)
			level.Sweeping = false;
		if (selection.Fill != Selection::Kind::Move)
		{
			level.ChangedSince = 0;
			level.ChangedAll = false;
		}
	}

	std::array<Vec4, 6> VulkanVoxels::GetCullPlanes(const Selection& selection) const noexcept
	{
		const float size = VoxelSize(selection.Level);
		const auto corner = [&](const std::array<std::uint32_t, 3>& cells)
		{
			return Vec3{ selection.Origin.X + static_cast<float>(cells[0]) * size,
				selection.Origin.Y + static_cast<float>(cells[1]) * size, selection.Origin.Z + static_cast<float>(cells[2]) * size };
		};
		const Vec3 low = corner(selection.Low);
		const Vec3 high = corner(selection.High);
		return { Vec4{ 1.0f, 0.0f, 0.0f, -low.X }, Vec4{ -1.0f, 0.0f, 0.0f, high.X },
			Vec4{ 0.0f, 1.0f, 0.0f, -low.Y }, Vec4{ 0.0f, -1.0f, 0.0f, high.Y },
			Vec4{ 0.0f, 0.0f, 1.0f, -low.Z }, Vec4{ 0.0f, 0.0f, -1.0f, high.Z } };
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
		std::array<VkImageMemoryBarrier2KHR, Levels * 3> barriers{};
		for (std::uint32_t level = 0; level < Levels; ++level)
			for (std::uint32_t kind = 0; kind < 3; ++kind)
			{
				auto& barrier = barriers[level * 3 + kind];
				barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
				barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR;
				barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR;
				barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
				barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				const auto& images = m_Levels[level];
				barrier.image = kind == 0 ? images.Albedo.Handle : kind == 1 ? images.Emission.Handle : images.Blocks.Handle;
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
		vkCmdFillBuffer(commands, m_Zeros->Get(), 0, VK_WHOLE_SIZE, 0);
		// The fills' clears copy from the zeros.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR |
			VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_SHADER_STORAGE_READ_BIT_KHR |
			VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT_KHR | VK_ACCESS_2_TRANSFER_READ_BIT_KHR);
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
		// The selected cells' texels, wrapped (Raven/Voxels.hlsli): along each axis one run, or two where the cells cross
		// the image's end; for the blocks, the same in units of a block, which the selection covers whole (G7).
		const float size = VoxelSize(selection.Level);
		const auto clear = [&](VkImage image, std::uint32_t unit)
		{
			const std::uint32_t extent = Resolution / unit;
			std::array<std::array<std::array<std::uint32_t, 2>, 2>, 3> runs{};
			std::array<std::size_t, 3> runCounts{};
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const auto base = static_cast<std::int64_t>(std::llround(Axis(selection.Origin, axis) / size));
				const std::int64_t low = (base + selection.Low[axis]) / unit;
				const auto first = static_cast<std::uint32_t>((low % extent + extent) % extent);
				const std::uint32_t count = (selection.High[axis] - selection.Low[axis]) / unit;
				const std::uint32_t before = std::min(count, extent - first);
				runs[axis][0] = { first, before };
				runs[axis][1] = { 0, count - before };
				runCounts[axis] = count > before ? 2 : 1;
			}
			std::array<VkBufferImageCopy, 8> copies{};
			std::uint32_t copyCount = 0;
			for (std::size_t x = 0; x < runCounts[0]; ++x)
				for (std::size_t y = 0; y < runCounts[1]; ++y)
					for (std::size_t z = 0; z < runCounts[2]; ++z)
					{
						auto& copy = copies[copyCount++];
						copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
						copy.imageOffset = { static_cast<std::int32_t>(runs[0][x][0]), static_cast<std::int32_t>(runs[1][y][0]),
							static_cast<std::int32_t>(runs[2][z][0]) };
						copy.imageExtent = { runs[0][x][1], runs[1][y][1], runs[2][z][1] };
					}
			vkCmdCopyBufferToImage(commands, m_Zeros->Get(), image, VK_IMAGE_LAYOUT_GENERAL, copyCount, copies.data());
		};
		clear(level.Albedo.Handle, 1);
		clear(level.Emission.Handle, 1);
		clear(level.Blocks.Handle, RAVEN_VOXEL_BLOCK);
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
		for (std::uint32_t axis = 0; axis < 3; ++axis)
		{
			const VoxelizeConstants constants{ axis, selection.Level, { PackCells(selection.Low), PackCells(selection.High) },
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
