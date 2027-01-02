#include "Renderer/Vulkan/VulkanProbes.hpp"

#include "Raven/Renderer/RendererConfig.hpp"
#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanGraphicsPipeline.hpp"
#include "Renderer/Vulkan/VulkanVoxels.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <numbers>
#include <stdexcept>
#include <string>

namespace Raven
{
	// Every allowed screen-probe tile holds the candidate grid a whole number of times (ScreenProbes.hlsli).
	static_assert(RendererConfig::ScreenProbeTileStep % RAVEN_SCREEN_PROBE_COLUMNS == 0 &&
		RendererConfig::ScreenProbeTileStep % RAVEN_SCREEN_PROBE_ROWS == 0);
	// The trace ranks candidates by distance above their cell's bits, so every cell must fit them.
	static_assert(RAVEN_SCREEN_PROBE_COLUMNS * RAVEN_SCREEN_PROBE_ROWS <= 1 << RAVEN_SCREEN_PROBE_CELL_BITS);

	namespace
	{
		constexpr VkImageSubresourceRange ColorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		// The update passes' sets: the bindless array, the frame, the rays, atlases and placements, the voxel copy.
		std::vector<ShaderImageBinding> UpdateImages(bool atlases)
		{
			using Kind = ShaderImageBinding::Kind;
			using Format = ShaderImageBinding::Format;
			std::vector<ShaderImageBinding> images{ { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			if (atlases)
			{
				images.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_IRRADIANCE_BINDING, Kind::StorageImage, 1, Format::Rgba16f });
				images.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_DISTANCE_BINDING, Kind::StorageImage, 1, Format::R32ui });
				images.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_PLACEMENT_BINDING, Kind::StorageImage, 1, Format::Rgba16f });
			}
			else
			{
				const auto voxels = VulkanVoxels::GetSetImages();
				images.insert(images.end(), voxels.begin(), voxels.end());
			}
			return images;
		}

		ShaderInterface UpdateInterface(bool atlases, std::uint32_t group)
		{
			using Constants = VulkanProbes::UpdateConstants;
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Compute;
			result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
			// The trace also lights its hits with the frame's local lights (G4).
			if (!atlases)
				result.Buffers.push_back(LocalLightBuffers(1).front());
			result.Buffers.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_RAY_BINDING, sizeof(Vec4), {} });
			// Each probe's state word: the blend keeps by it (G6), and the trace bounces light only after a first update.
			result.Buffers.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_STATE_BINDING, sizeof(std::uint32_t), {} });
			// Where each probe traces from: the trace reads it, the blend writes the next (GI-G step 2).
			result.Buffers.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_MOVE_BINDING, sizeof(Vec4), {} });
			result.Images = UpdateImages(atlases);
			result.PushConstantOffsets = { offsetof(Constants, Ranges), offsetof(Constants, Rotation),
				offsetof(Constants, Settings) };
			result.LocalSize = { group, 1, 1 };
			return result;
		}

		// A uniform random rotation from a frame count (Shoemake's quaternion from three uniform numbers), as three rows.
		std::array<Vec4, 3> RayRotation(std::uint64_t frame)
		{
			const auto next = [&frame]
			{
				// SplitMix64.
				std::uint64_t z = (frame += 0x9e3779b97f4a7c15ull);
				z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
				z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
				return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
			};
			const double u1 = next();
			const double u2 = next() * 2.0 * std::numbers::pi;
			const double u3 = next() * 2.0 * std::numbers::pi;
			const double x = std::sqrt(1.0 - u1) * std::sin(u2);
			const double y = std::sqrt(1.0 - u1) * std::cos(u2);
			const double z = std::sqrt(u1) * std::sin(u3);
			const double w = std::sqrt(u1) * std::cos(u3);
			const auto row = [](double a, double b, double c) { return Vec4{ static_cast<float>(a), static_cast<float>(b),
				static_cast<float>(c), 0.0f }; };
			return { row(1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
				row(2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
				row(2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)) };
		}
	}

	struct VulkanProbes::Pipelines
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Trace = VK_NULL_HANDLE;
		VkPipeline Blend = VK_NULL_HANDLE;

		~Pipelines()
		{
			if (Trace != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Trace, nullptr);
			if (Blend != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Blend, nullptr);
		}
	};

	struct VulkanProbes::SurfacePipeline
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Handle = VK_NULL_HANDLE;

		~SurfacePipeline()
		{
			if (Handle != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Handle, nullptr);
		}
	};

	struct VulkanProbes::ViewPipeline
	{
		explicit ViewPipeline(const VulkanDevice& device) : Handles(device) {}
		VulkanPipelineHandles Handles;
	};

	VulkanProbes::VulkanProbes(const VulkanDevice& device, VulkanFrameTimeline& timeline, VulkanTextureDescriptors& bindless,
		bool available, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout voxelLayout, const Programs& programs)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Bindless(bindless), m_Device(device.Get()), m_Available(available),
		  m_FrameLayout(frameLayout), m_VoxelLayout(voxelLayout)
	{
		static_assert(RAVEN_PROBE_RAYS <= RAVEN_PROBE_BLEND_GROUP, "the blend pass loads one ray per thread");
		static_assert(std::ranges::all_of(Grid, [](std::int32_t side) { return side > 0 && (side & (side - 1)) == 0; }),
			"the shaders wrap cells into slots by masks");
		static_assert(RAVEN_PROBE_DISTANCE * RAVEN_PROBE_DISTANCE == RAVEN_PROBE_BLEND_GROUP,
			"the blend pass averages one distance texel per thread");
		if (!m_Available)
			return;
		try
		{
			// The state words are read by the blend and by the probe views' fragments.
			const std::array<VkDescriptorSetLayoutBinding, 6> bindings{ {
				{ RAVEN_PROBE_RAY_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_IRRADIANCE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_DISTANCE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_STATE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
					VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
				{ RAVEN_PROBE_PLACEMENT_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_MOVE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr } } };
			VkDescriptorSetLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layout.bindingCount = static_cast<std::uint32_t>(bindings.size());
			layout.pBindings = bindings.data();
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_Layout), m_Layout,
				"vkCreateDescriptorSetLayout (probes)");

			const std::array<VkDescriptorPoolSize, 2> sizes{ { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 } } };
			VkDescriptorPoolCreateInfo pool{};
			pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			pool.maxSets = 1;
			pool.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
			pool.pPoolSizes = sizes.data();
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_Pool), m_Pool, "vkCreateDescriptorPool (probes)");
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Pool;
			allocation.descriptorSetCount = 1;
			allocation.pSetLayouts = &m_Layout;
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, &m_Set), "vkAllocateDescriptorSets (probes)");

			// Set 2 is the probes' own: the update passes need no scene set, and the voxels stay at set 3.
			const std::array<VkDescriptorSetLayout, 4> sets{ bindless.GetBindlessLayout(), m_FrameLayout, m_Layout,
				m_VoxelLayout };
			const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(UpdateConstants) };
			m_UpdateLayout = CreatePipelineLayout(m_DeviceOwner, sets, std::span(&range, 1), "probe update");

			// The passes on the view's surfaces: the bindless array, the frame, the slot's image at set 2, and for the
			// passes that trace, the reflections and the screen probes, the voxel copy at set 3.
			const VkDescriptorSetLayoutBinding target{ 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT,
				nullptr };
			layout.bindingCount = 1;
			layout.pBindings = &target;
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_SurfaceTargetLayout),
				m_SurfaceTargetLayout, "vkCreateDescriptorSetLayout (probe surfaces)");
			constexpr auto targets = static_cast<std::uint32_t>(FramesInFlight * SurfacePasses);
			const VkDescriptorPoolSize targetSize{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, targets };
			pool.maxSets = targets;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &targetSize;
			CheckCreation(vkCreateDescriptorPool(m_Device, &pool, nullptr, &m_SurfacePool), m_SurfacePool,
				"vkCreateDescriptorPool (probe surfaces)");
			std::array<VkDescriptorSetLayout, FramesInFlight> targetLayouts{};
			targetLayouts.fill(m_SurfaceTargetLayout);
			allocation.descriptorPool = m_SurfacePool;
			allocation.descriptorSetCount = static_cast<std::uint32_t>(FramesInFlight);
			allocation.pSetLayouts = targetLayouts.data();
			const VkPushConstantRange surfaceRange{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SurfaceConstants) };
			for (std::size_t pass = 0; pass < SurfacePasses; ++pass)
			{
				auto& surface = m_Surfaces[pass];
				CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, surface.Targets.data()),
					"vkAllocateDescriptorSets (probe surfaces)");
				const std::array<VkDescriptorSetLayout, 4> surfaceSets{ bindless.GetBindlessLayout(), m_FrameLayout,
					m_SurfaceTargetLayout, m_VoxelLayout };
				const auto kind = static_cast<SurfacePass>(pass);
				surface.Layout = CreatePipelineLayout(m_DeviceOwner, std::span(surfaceSets).first(ShapeOf(kind).Traces ? 4 : 3),
					std::span(&surfaceRange, 1), ShapeOf(kind).Name);
			}

			CreateAtlas(m_Irradiance, IrradianceTile, IrradianceFormat, IrradianceFormat, "probe light");
			CreateAtlas(m_Distance, DistanceTile, DistanceStorageFormat, DistanceSampledFormat, "probe distances");
			CreateAtlas(m_Placement, 1, PlacementFormat, PlacementFormat, "probe placements");
			m_Rays = std::make_unique<VulkanBuffer>(m_DeviceOwner, static_cast<VkDeviceSize>(MaxUpdates) * Rays * sizeof(Vec4),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::DeviceLocal);
			// Never cleared: a slot's entry is read only once the slot has traced its cell (the state word's New bit).
			m_Moves = std::make_unique<VulkanBuffer>(m_DeviceOwner, VkDeviceSize{ TotalProbes } * sizeof(Vec4),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::DeviceLocal);
			// Written each frame by vkCmdUpdateBuffer, which takes at most 65536 bytes.
			static_assert(TotalProbes * sizeof(std::uint32_t) <= 65536);
			m_States = std::make_unique<VulkanBuffer>(m_DeviceOwner, VkDeviceSize{ TotalProbes } * sizeof(std::uint32_t),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VulkanBuffer::Mapping::DeviceLocal);
			m_Words.resize(TotalProbes);
			m_History.assign(TotalProbes, Restart);
			m_Updated.assign(TotalProbes, Never);
			m_Changed.assign(TotalProbes, Never);

			// One set for every frame: the frames on the one queue use the rays, atlases, states and placements in order.
			// By binding, in the order of bindings above.
			const std::array<VkDescriptorBufferInfo, 6> buffers{ { { m_Rays->Get(), 0, VK_WHOLE_SIZE }, {}, {},
				{ m_States->Get(), 0, VK_WHOLE_SIZE }, {}, { m_Moves->Get(), 0, VK_WHOLE_SIZE } } };
			const std::array<VkDescriptorImageInfo, 6> images{ { {},
				{ VK_NULL_HANDLE, m_Irradiance.Storage, VK_IMAGE_LAYOUT_GENERAL },
				{ VK_NULL_HANDLE, m_Distance.Storage, VK_IMAGE_LAYOUT_GENERAL }, {},
				{ VK_NULL_HANDLE, m_Placement.Storage, VK_IMAGE_LAYOUT_GENERAL }, {} } };
			std::array<VkWriteDescriptorSet, bindings.size()> writes{};
			for (std::size_t index = 0; index < writes.size(); ++index)
			{
				writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[index].dstSet = m_Set;
				writes[index].dstBinding = bindings[index].binding;
				writes[index].descriptorCount = 1;
				writes[index].descriptorType = bindings[index].descriptorType;
				if (bindings[index].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
					writes[index].pBufferInfo = &buffers[index];
				else
					writes[index].pImageInfo = &images[index];
			}
			vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
			VulkanPipelineSwaps::Apply([&](VulkanPipelineSwaps& swaps) { PreparePipelines(programs, swaps); });
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanProbes::~VulkanProbes()
	{
		Destroy();
	}

	void VulkanProbes::Destroy() noexcept
	{
		m_View.reset();
		for (auto& surface : m_Surfaces)
		{
			surface.Pipeline.reset();
			if (surface.Layout != VK_NULL_HANDLE)
				vkDestroyPipelineLayout(m_Device, surface.Layout, nullptr);
			surface = {};
		}
		if (m_SurfacePool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_SurfacePool, nullptr);
		if (m_SurfaceTargetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_SurfaceTargetLayout, nullptr);
		m_SurfacePool = VK_NULL_HANDLE;
		m_SurfaceTargetLayout = VK_NULL_HANDLE;
		m_Pipelines.reset();
		m_Rays.reset();
		m_States.reset();
		m_Moves.reset();
		const auto& memory = m_DeviceOwner.GetMemory();
		for (auto* atlas : { &m_Irradiance, &m_Distance, &m_Placement })
		{
			if (atlas->Element != 0)
				m_Bindless.ReleaseElement(atlas->Element);
			if (atlas->Sampled != VK_NULL_HANDLE && atlas->Sampled != atlas->Storage)
				vkDestroyImageView(m_Device, atlas->Sampled, nullptr);
			if (atlas->Storage != VK_NULL_HANDLE)
				vkDestroyImageView(m_Device, atlas->Storage, nullptr);
			if (atlas->Handle != VK_NULL_HANDLE)
				memory.DestroyImage(atlas->Handle, atlas->Allocation);
			*atlas = {};
		}
		if (m_UpdateLayout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_UpdateLayout, nullptr);
		if (m_Pool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Pool, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_Layout, nullptr);
		m_UpdateLayout = VK_NULL_HANDLE;
		m_Pool = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
		m_Set = VK_NULL_HANDLE;
	}

	void VulkanProbes::CreateAtlas(Atlas& atlas, std::uint32_t tile, VkFormat storage, VkFormat sampled, const char* name)
	{
		VkImageCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		// The distances are written as words and read as two halves.
		info.flags = storage != sampled ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
		info.imageType = VK_IMAGE_TYPE_2D;
		info.format = storage;
		info.extent = { TilesAcross * tile, TilesDown * tile, 1 };
		info.mipLevels = 1;
		info.arrayLayers = 1;
		info.samples = VK_SAMPLE_COUNT_1_BIT;
		info.tiling = VK_IMAGE_TILING_OPTIMAL;
		info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		atlas.Handle = m_DeviceOwner.GetMemory().CreateImage(info, false, atlas.Allocation);
		const auto createView = [&](VkFormat format, VkImageView& view)
		{
			VkImageViewCreateInfo create{};
			create.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			create.image = atlas.Handle;
			create.viewType = VK_IMAGE_VIEW_TYPE_2D;
			create.format = format;
			create.subresourceRange = ColorRange;
			CheckCreation(vkCreateImageView(m_Device, &create, nullptr, &view), view,
				(std::string("vkCreateImageView (") + name + ")").c_str());
		};
		createView(storage, atlas.Storage);
		if (storage != sampled)
			createView(sampled, atlas.Sampled);
		else
			atlas.Sampled = atlas.Storage;
		atlas.Element = m_Bindless.BindView(atlas.Sampled, VK_IMAGE_LAYOUT_GENERAL);
		if (atlas.Element == 0)
			throw std::runtime_error(std::string("No bindless element is free for the ") + name);
	}

	ShaderInterface VulkanProbes::GetTraceInterface()
	{
		return UpdateInterface(false, Rays);
	}

	ShaderInterface VulkanProbes::GetBlendInterface()
	{
		return UpdateInterface(true, RAVEN_PROBE_BLEND_GROUP);
	}

	ShaderInterface VulkanProbes::GetViewFragmentInterface()
	{
		using Kind = ShaderImageBinding::Kind;
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Fragment;
		result.Outputs = { { 0, 4 }, { 1, 2 } };
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		result.Buffers.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_STATE_BINDING, sizeof(std::uint32_t), {} });
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
		result.PushConstantOffsets = { offsetof(ViewConstants, ClipToWorld), offsetof(ViewConstants, Shows),
			offsetof(ViewConstants, Padding) };
		return result;
	}

	ShaderInterface VulkanProbes::GetSurfaceInterface(SurfacePass pass)
	{
		using Kind = ShaderImageBinding::Kind;
		using Format = ShaderImageBinding::Format;
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 },
			{ 2, 0, Kind::StorageImage, 1, Format::Rgba16f } };
		if (ShapeOf(pass).Traces)
		{
			// The traced rays light their hits as the probes' do (VoxelLight.hlsli).
			result.Buffers.push_back(LocalLightBuffers(1).front());
			const auto voxels = UpdateImages(false);
			result.Images.insert(result.Images.end(), voxels.begin() + 2, voxels.end());
		}
		result.PushConstantOffsets = { offsetof(SurfaceConstants, ClipToWorld), offsetof(SurfaceConstants, Depth),
			offsetof(SurfaceConstants, Width), offsetof(SurfaceConstants, Height), offsetof(SurfaceConstants, Frame),
			offsetof(SurfaceConstants, Previous), offsetof(SurfaceConstants, Probes), offsetof(SurfaceConstants, History),
			offsetof(SurfaceConstants, PreviousDepth), offsetof(SurfaceConstants, Tile), offsetof(SurfaceConstants, Padding) };
		const auto& threads = ShapeOf(pass).Threads;
		result.LocalSize = { threads[0], threads[1], 1 };
		return result;
	}

	void VulkanProbes::PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps)
	{
		if (!m_Available)
			return;
		std::shared_ptr<Pipelines> update;
		if (!programs.Trace.empty() || !programs.Blend.empty())
		{
			if (programs.Trace.empty() || programs.Blend.empty())
				throw std::invalid_argument("The probe update pipelines are built from both their programs");
			update = std::make_shared<Pipelines>();
			update->Device = m_Device;
			update->Trace = CreateComputePipeline(m_DeviceOwner, m_UpdateLayout, programs.Trace,
				"vkCreateComputePipelines (probe trace)");
			update->Blend = CreateComputePipeline(m_DeviceOwner, m_UpdateLayout, programs.Blend,
				"vkCreateComputePipelines (probe blend)");
		}
		const std::array<std::span<const std::uint32_t>, SurfacePasses> surfacePrograms{ programs.Light,
			programs.Reflections, programs.ScreenProbes, programs.ScreenProbeFilter };
		std::array<std::shared_ptr<const SurfacePipeline>, SurfacePasses> surfaces{};
		for (std::size_t pass = 0; pass < SurfacePasses; ++pass)
		{
			if (surfacePrograms[pass].empty())
				continue;
			auto next = std::make_shared<SurfacePipeline>();
			next->Device = m_Device;
			next->Handle = CreateComputePipeline(m_DeviceOwner, m_Surfaces[pass].Layout, surfacePrograms[pass],
				"vkCreateComputePipelines (probe surfaces)");
			surfaces[pass] = std::move(next);
		}
		auto view = PrepareView(programs.ViewVertex, programs.ViewFragment);
		swaps.Add([this, nextUpdate = std::move(update), nextSurfaces = std::move(surfaces),
			nextView = std::move(view)]() mutable
		{
			if (nextUpdate)
			{
				if (m_Pipelines)
					m_Timeline.Retire(std::move(m_Pipelines));
				m_Pipelines = std::move(nextUpdate);
			}
			for (std::size_t pass = 0; pass < SurfacePasses; ++pass)
				if (nextSurfaces[pass])
				{
					if (m_Surfaces[pass].Pipeline)
						m_Timeline.Retire(std::move(m_Surfaces[pass].Pipeline));
					m_Surfaces[pass].Pipeline = std::move(nextSurfaces[pass]);
				}
			if (nextView)
				UseView(std::move(*nextView));
		});
	}

	void VulkanProbes::UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth)
	{
		const std::array<VkFormat, 3> formats{ color, motion, depth };
		if (!m_Available || formats == m_SceneFormats)
			return;
		m_SceneFormats = formats;
		BuildViewPipeline();
	}


	std::optional<VulkanProbes::PreparedView> VulkanProbes::PrepareView(std::span<const std::uint32_t> vertex,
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

	void VulkanProbes::UseView(PreparedView view) noexcept
	{
		m_ViewVertex = std::move(view.Vertex);
		m_ViewFragment = std::move(view.Fragment);
		if (!view.Pipeline)
			return;
		if (m_View)
			m_Timeline.Retire(std::move(m_View));
		m_View = std::move(view.Pipeline);
	}

	void VulkanProbes::BuildViewPipeline()
	{
		UseView({ m_ViewVertex, m_ViewFragment, CreateViewPipeline(m_ViewVertex, m_ViewFragment) });
	}

	std::shared_ptr<const VulkanProbes::ViewPipeline> VulkanProbes::CreateViewPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment) const
	{
		if (m_SceneFormats[2] == VK_FORMAT_UNDEFINED || vertex.empty() || fragment.empty())
			return nullptr;
		auto next = std::make_shared<ViewPipeline>(m_DeviceOwner);
		// The probes' own set for their state words (the age view).
		const std::array<VkDescriptorSetLayout, 3> sets{ m_Bindless.GetBindlessLayout(), m_FrameLayout, m_Layout };
		const VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ViewConstants) };
		next->Handles.Layout = CreatePipelineLayout(m_DeviceOwner, sets, std::span(&range, 1), "probe view");
		const std::array<VkFormat, 2> colors{ m_SceneFormats[0], m_SceneFormats[1] };
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ WriteColor(),
			WriteColor(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT) };
		GraphicsPipelineDesc pipeline;
		pipeline.Label = "probe view";
		pipeline.Layout = next->Handles.Layout;
		pipeline.VertexWords = vertex;
		pipeline.FragmentWords = fragment;
		pipeline.ColorFormats = colors;
		pipeline.ColorWrites = writes;
		// The spheres' own depth against the scene's (reverse-Z: nearer is larger).
		pipeline.DepthFormat = m_SceneFormats[2];
		pipeline.DepthTest = true;
		pipeline.DepthWrite = true;
		pipeline.DepthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL;
		next->Handles.Pipeline = CreateGraphicsPipeline(m_DeviceOwner, pipeline);
		return next;
	}

	VulkanProbes::Plan VulkanProbes::PlanFrame(const GlobalIlluminationView& view, std::uint32_t cascades,
		std::uint32_t updates) const
	{
		Plan plan;
		cascades = std::min(cascades, Cascades);
		updates = std::min(updates, MaxUpdates);
		if (!m_Available || cascades == 0)
			return plan;
		float spacing = Spacing;
		for (std::uint32_t cascade = 0; cascade < cascades; ++cascade, spacing *= static_cast<float>(CascadeScale))
		{
			// Placed as the voxel copy's levels are, by the grid's half width.
			const Vec3 anchor = view.Anchor(0.5f * static_cast<float>(Grid[0]) * spacing);
			const std::array<float, 3> focus{ anchor.X, anchor.Y, anchor.Z };
			auto& origin = plan.Origins[cascade];
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				origin[axis] = static_cast<std::int32_t>(std::floor(focus[axis] / spacing + 0.5f)) - Grid[axis] / 2;
				if (m_Placed[cascade] && std::abs(origin[axis] - m_Origins[cascade][axis]) >= Grid[axis])
					plan.Reset = true;
			}
			plan.Placements[cascade] = { static_cast<float>(origin[0]) * spacing, static_cast<float>(origin[1]) * spacing,
				static_cast<float>(origin[2]) * spacing, spacing };
		}
		// Half the updates to the finest cascade, the rest shared by the others; each cascade's turn goes on from where it
		// stopped.
		plan.Cursors = m_Cursors;
		std::uint32_t first = 0;
		for (std::uint32_t cascade = 0; cascade < cascades; ++cascade)
		{
			const std::uint32_t others = cascades - 1;
			std::uint32_t count = others == 0 ? updates : cascade == 0 ? updates - (updates / 2 / others) * others :
				updates / 2 / others;
			count = std::min(count, ProbesPerCascade);
			plan.Update.Ranges[cascade] = { cascade, m_Cursors[cascade], count, first };
			plan.Cursors[cascade] = (m_Cursors[cascade] + count) % ProbesPerCascade;
			first += count;
		}
		plan.Updates = first;
		plan.Update.Rotation = RayRotation(m_Frames);
		plan.Update.Settings = { first, 0, 0, 0 };
		return plan;
	}

	std::optional<std::array<Vec3, 2>> VulkanProbes::GetReach(const Plan& plan) noexcept
	{
		std::optional<std::array<Vec3, 2>> reach;
		for (const auto& placement : plan.Placements)
		{
			const float spacing = placement.W;
			if (spacing <= 0.0f)
				continue;
			const Vec3 low{ placement.X - spacing, placement.Y - spacing, placement.Z - spacing };
			const Vec3 high{ placement.X + static_cast<float>(Grid[0]) * spacing, placement.Y + static_cast<float>(Grid[1]) * spacing,
				placement.Z + static_cast<float>(Grid[2]) * spacing };
			if (!reach)
				reach = std::array{ low, high };
			else
				*reach = { Vec3{ std::min(low.X, (*reach)[0].X), std::min(low.Y, (*reach)[0].Y), std::min(low.Z, (*reach)[0].Z) },
					Vec3{ std::max(high.X, (*reach)[1].X), std::max(high.Y, (*reach)[1].Y), std::max(high.Z, (*reach)[1].Z) } };
		}
		return reach;
	}

	bool VulkanProbes::TakesNewCell(const Plan& plan, std::uint32_t cascade, std::uint32_t index) const noexcept
	{
		if (plan.Reset || !m_Placed[cascade])
			return true;
		// The cell a slot holds is the one congruent to it within the grid from the origin.
		const std::array<std::int32_t, 3> slot{ static_cast<std::int32_t>(index % Grid[0]),
			static_cast<std::int32_t>(index / Grid[0] % Grid[1]), static_cast<std::int32_t>(index / (Grid[0] * Grid[1])) };
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			const auto cell = [&](std::int32_t origin) { return origin + ((slot[axis] - origin) & (Grid[axis] - 1)); };
			if (cell(plan.Origins[cascade][axis]) != cell(m_Origins[cascade][axis]))
				return true;
		}
		return false;
	}

	void VulkanProbes::Submitted(const Plan& plan) noexcept
	{
		if (!m_Available)
			return;
		for (std::uint32_t cascade = 0; cascade < Cascades; ++cascade)
		{
			if (plan.Placements[cascade].W <= 0.0f)
				continue;
			// Slots that took another cell start their history again.
			for (std::uint32_t index = 0; index < ProbesPerCascade; ++index)
				if (TakesNewCell(plan, cascade, index))
				{
					m_History[cascade * ProbesPerCascade + index] = Restart;
					m_Updated[cascade * ProbesPerCascade + index] = Never;
				}
		}
		// Each updated probe counts one more update.
		for (const auto& range : plan.Update.Ranges)
			for (std::uint32_t update = 0; update < range[2]; ++update)
			{
				const std::uint32_t probe = range[0] * ProbesPerCascade + (range[1] + update) % ProbesPerCascade;
				m_History[probe] = static_cast<std::uint8_t>(std::min<std::uint32_t>(m_History[probe] + 1u, 255u));
				m_Updated[probe] = m_Frames;
			}
		for (std::uint32_t cascade = 0; cascade < Cascades; ++cascade)
		{
			if (plan.Placements[cascade].W <= 0.0f)
				continue;
			m_Origins[cascade] = plan.Origins[cascade];
			m_Placed[cascade] = true;
		}
		m_Cursors = plan.Cursors;
		++m_Frames;
	}

	void VulkanProbes::Forget(std::uint8_t history) noexcept
	{
		for (auto& count : m_History)
			count = std::min(count, history);
	}

	void VulkanProbes::Forget(const Vec3& low, const Vec3& high) noexcept
	{
		float spacing = Spacing;
		for (std::uint32_t cascade = 0; cascade < Cascades; ++cascade, spacing *= static_cast<float>(CascadeScale))
		{
			if (!m_Placed[cascade])
				continue;
			// The probes a spacing or less outside the box: the light between them and their neighbours reaches it.
			const std::array<float, 3> from{ low.X, low.Y, low.Z };
			const std::array<float, 3> to{ high.X, high.Y, high.Z };
			std::array<std::int32_t, 3> first{};
			std::array<std::int32_t, 3> last{};
			bool empty = false;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const std::int32_t origin = m_Origins[cascade][axis];
				first[axis] = std::max(origin, static_cast<std::int32_t>(std::ceil(from[axis] / spacing - 1.0f)));
				last[axis] = std::min(origin + Grid[axis] - 1, static_cast<std::int32_t>(std::floor(to[axis] / spacing + 1.0f)));
				empty = empty || first[axis] > last[axis];
			}
			if (empty)
				continue;
			for (std::int32_t z = first[2]; z <= last[2]; ++z)
				for (std::int32_t y = first[1]; y <= last[1]; ++y)
					for (std::int32_t x = first[0]; x <= last[0]; ++x)
					{
						const auto index = static_cast<std::uint32_t>((x & (Grid[0] - 1)) +
							Grid[0] * ((y & (Grid[1] - 1)) + Grid[1] * (z & (Grid[2] - 1))));
						const std::uint32_t probe = cascade * ProbesPerCascade + index;
						const bool continuing = m_Changed[probe] != Never && m_Frames - m_Changed[probe] <= ContinuingFrames;
						m_History[probe] = std::min(m_History[probe], continuing ? Follow : Restart);
						m_Changed[probe] = m_Frames;
					}
		}
	}

	void VulkanProbes::RecordFirstUse(VkCommandBuffer commands) const
	{
		if (!m_FirstUse)
			return;
		m_FirstUse = false;
		const auto& vk = m_DeviceOwner.GetCommands();
		const std::array<VkImage, 3> images{ m_Irradiance.Handle, m_Distance.Handle, m_Placement.Handle };
		std::array<VkImageMemoryBarrier2KHR, images.size()> barriers{};
		for (std::size_t index = 0; index < barriers.size(); ++index)
		{
			auto& barrier = barriers[index];
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
			barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR;
			barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR;
			barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = images[index];
			barrier.subresourceRange = ColorRange;
		}
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
		dependency.pImageMemoryBarriers = barriers.data();
		vk.PipelineBarrier2(commands, &dependency);
		const VkClearColorValue empty{};
		for (const VkImage image : images)
			vkCmdClearColorImage(commands, image, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
	}

	void VulkanProbes::RecordClear(VkCommandBuffer commands) const
	{
		const auto& vk = m_DeviceOwner.GetCommands();
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		const VkClearColorValue empty{};
		for (const VkImage image : { m_Irradiance.Handle, m_Distance.Handle, m_Placement.Handle })
			vkCmdClearColorImage(commands, image, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
	}

	void VulkanProbes::RecordUpdate(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
		VkDescriptorSet voxels, const Plan& plan) const
	{
		if (!m_Available || !m_Pipelines || plan.Updates == 0)
			return;
		const auto& vk = m_DeviceOwner.GetCommands();
		const bool first = m_FirstUse;
		RecordFirstUse(commands);
		if (plan.Reset && !first)
			RecordClear(commands);
		// The probes' state words for this frame (G6): the history its blend counts, the age each probe will have once
		// it is done, 0 for those it updates, and whether its slot holds a cell it has not traced (GI-G step 2).
		std::array<bool, Cascades> kept{};
		for (std::uint32_t cascade = 0; cascade < Cascades; ++cascade)
			kept[cascade] = plan.Placements[cascade].W > 0.0f;
		for (std::uint32_t probe = 0; probe < TotalProbes; ++probe)
		{
			const std::uint32_t cascade = probe / ProbesPerCascade;
			const bool fresh = !kept[cascade] || TakesNewCell(plan, cascade, probe % ProbesPerCascade);
			const std::uint32_t history = fresh ? Restart : m_History[probe];
			const std::uint64_t updated = fresh ? Never : m_Updated[probe];
			const std::uint32_t age = updated == Never ? 255u :
				static_cast<std::uint32_t>(std::min<std::uint64_t>(m_Frames - updated, 254u));
			m_Words[probe] = history | (age << 8) | (updated == Never ? NewCellBit : 0u);
		}
		for (const auto& range : plan.Update.Ranges)
			for (std::uint32_t update = 0; update < range[2]; ++update)
				m_Words[range[0] * ProbesPerCascade + (range[1] + update) % ProbesPerCascade] &= ~(0xFFu << 8);
		// After the last frame's blend and views read them.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		vkCmdUpdateBuffer(commands, m_States->Get(), 0, TotalProbes * sizeof(std::uint32_t), m_Words.data());
		// Earlier reads of the maps and rays (the last frame's shading and blend), and any clear, finish first.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR |
			VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR |
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		const std::array<VkDescriptorSet, 4> sets{ bindless, frame, m_Set, voxels };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_UpdateLayout, 0,
			static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, m_UpdateLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(UpdateConstants), &plan.Update);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Trace);
		vkCmdDispatch(commands, plan.Updates, 1, 1);
		// The rays to the blend, and the trace's reads of the maps before the blend writes them.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Blend);
		vkCmdDispatch(commands, plan.Updates, 1, 1);
		// The maps, and the state words for the views.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
			VK_ACCESS_2_SHADER_WRITE_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR);
	}

	void VulkanProbes::BindSurfaceTarget(SurfacePass pass, std::size_t slot, VkImageView target)
	{
		if (!m_Available)
			return;
		// The slot's previous frame has completed before the graph that owns the image is rebuilt.
		const VkDescriptorImageInfo image{ VK_NULL_HANDLE, target, VK_IMAGE_LAYOUT_GENERAL };
		VkWriteDescriptorSet write{};
		write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		write.dstSet = m_Surfaces[static_cast<std::size_t>(pass)].Targets.at(slot);
		write.descriptorCount = 1;
		write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		write.pImageInfo = &image;
		vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
	}

	void VulkanProbes::RecordSurfacePass(SurfacePass pass, VkCommandBuffer commands, std::size_t slot,
		VkDescriptorSet bindless, VkDescriptorSet frame, VkDescriptorSet voxels, const SurfaceConstants& constants,
		VkExtent2D extent) const
	{
		const auto& surface = m_Surfaces[static_cast<std::size_t>(pass)];
		if (!m_Available || !surface.Pipeline)
			return;
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, surface.Pipeline->Handle);
		const std::array<VkDescriptorSet, 4> sets{ bindless, frame, surface.Targets.at(slot), voxels };
		const auto& shape = ShapeOf(pass);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, surface.Layout, 0, shape.Traces ? 4u : 3u,
			sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, surface.Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
		vkCmdDispatch(commands, (extent.width + shape.Texels[0] - 1) / shape.Texels[0],
			(extent.height + shape.Texels[1] - 1) / shape.Texels[1], 1);
	}

	void VulkanProbes::RecordView(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
		const ViewConstants& constants) const
	{
		if (!m_Available || !m_View)
			return;
		const auto layout = m_View->Handles.Layout;
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_View->Handles.Pipeline);
		const std::array<VkDescriptorSet, 3> sets{ bindless, frame, m_Set };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 3, sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
		vkCmdDraw(commands, 3, 1, 0, 0);
	}
}
