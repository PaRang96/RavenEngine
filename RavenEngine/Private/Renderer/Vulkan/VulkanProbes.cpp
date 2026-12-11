#include "Renderer/Vulkan/VulkanProbes.hpp"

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
	namespace
	{
		constexpr VkImageSubresourceRange ColorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

		// The update passes' sets: the bindless array, the frame, the rays and atlases, the voxel copy.
		std::vector<ShaderImageBinding> UpdateImages(bool atlases)
		{
			using Kind = ShaderImageBinding::Kind;
			using Format = ShaderImageBinding::Format;
			std::vector<ShaderImageBinding> images{ { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			if (atlases)
			{
				images.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_IRRADIANCE_BINDING, Kind::StorageImage, 1, Format::Rgba16f });
				images.push_back({ RAVEN_PROBE_SET, RAVEN_PROBE_DISTANCE_BINDING, Kind::StorageImage, 1, Format::R32ui });
			}
			else
				for (std::uint32_t level = 0; level < VulkanVoxels::Levels; ++level)
				{
					images.push_back({ RAVEN_VOXEL_SET, RAVEN_VOXEL_ALBEDO + level, Kind::StorageVolume, 1, Format::R32ui });
					images.push_back({ RAVEN_VOXEL_SET, RAVEN_VOXEL_EMISSION + level, Kind::StorageVolume, 1, Format::R32ui });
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
			const std::array<VkDescriptorSetLayoutBinding, 3> bindings{ {
				{ RAVEN_PROBE_RAY_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_IRRADIANCE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
				{ RAVEN_PROBE_DISTANCE_BINDING, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr } } };
			VkDescriptorSetLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layout.bindingCount = static_cast<std::uint32_t>(bindings.size());
			layout.pBindings = bindings.data();
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &layout, nullptr, &m_Layout), m_Layout,
				"vkCreateDescriptorSetLayout (probes)");

			const std::array<VkDescriptorPoolSize, 2> sizes{ { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 } } };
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
			// reflections the voxel copy at set 3.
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
				const bool traces = static_cast<SurfacePass>(pass) == SurfacePass::Reflections;
				surface.Layout = CreatePipelineLayout(m_DeviceOwner, std::span(surfaceSets).first(traces ? 4 : 3),
					std::span(&surfaceRange, 1), traces ? "reflections" : "probe light");
			}

			CreateAtlas(m_Irradiance, IrradianceTile, IrradianceFormat, IrradianceFormat, "probe light");
			CreateAtlas(m_Distance, DistanceTile, DistanceStorageFormat, DistanceSampledFormat, "probe distances");
			m_Rays = std::make_unique<VulkanBuffer>(m_DeviceOwner, static_cast<VkDeviceSize>(MaxUpdates) * Rays * sizeof(Vec4),
				VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::DeviceLocal);

			// One set for every frame: the frames on the one queue use the rays and atlases in order.
			const VkDescriptorBufferInfo rays{ m_Rays->Get(), 0, VK_WHOLE_SIZE };
			const std::array<VkDescriptorImageInfo, 2> images{ {
				{ VK_NULL_HANDLE, m_Irradiance.Storage, VK_IMAGE_LAYOUT_GENERAL },
				{ VK_NULL_HANDLE, m_Distance.Storage, VK_IMAGE_LAYOUT_GENERAL } } };
			std::array<VkWriteDescriptorSet, 3> writes{};
			for (std::size_t index = 0; index < writes.size(); ++index)
			{
				writes[index].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[index].dstSet = m_Set;
				writes[index].dstBinding = bindings[index].binding;
				writes[index].descriptorCount = 1;
				writes[index].descriptorType = bindings[index].descriptorType;
				if (index == 0)
					writes[index].pBufferInfo = &rays;
				else
					writes[index].pImageInfo = &images[index - 1];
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
		const auto& memory = m_DeviceOwner.GetMemory();
		for (auto* atlas : { &m_Irradiance, &m_Distance })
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
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
		result.PushConstantOffsets = { offsetof(ViewConstants, ClipToWorld) };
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
		if (pass == SurfacePass::Reflections)
		{
			// The reflections' rays light their hits as the probes' do (VoxelLight.hlsli).
			result.Buffers.push_back(LocalLightBuffers(1).front());
			const auto voxels = UpdateImages(false);
			result.Images.insert(result.Images.end(), voxels.begin() + 2, voxels.end());
		}
		result.PushConstantOffsets = { offsetof(SurfaceConstants, ClipToWorld), offsetof(SurfaceConstants, Depth),
			offsetof(SurfaceConstants, Width), offsetof(SurfaceConstants, Height), offsetof(SurfaceConstants, Frame),
			offsetof(SurfaceConstants, Previous), offsetof(SurfaceConstants, Padding) };
		result.LocalSize = { SurfaceGroupSide, SurfaceGroupSide, 1 };
		return result;
	}

	void VulkanProbes::ReplacePipelines(const Programs& programs)
	{
		if (!m_Available)
			return;
		if (!programs.Trace.empty() || !programs.Blend.empty())
		{
			if (programs.Trace.empty() || programs.Blend.empty())
				throw std::invalid_argument("The probe update pipelines are built from both their programs");
			auto next = std::make_shared<Pipelines>();
			next->Device = m_Device;
			next->Trace = CreateComputePipeline(m_DeviceOwner, m_UpdateLayout, programs.Trace,
				"vkCreateComputePipelines (probe trace)");
			next->Blend = CreateComputePipeline(m_DeviceOwner, m_UpdateLayout, programs.Blend,
				"vkCreateComputePipelines (probe blend)");
			if (m_Pipelines)
				m_Timeline.Retire(std::move(m_Pipelines));
			m_Pipelines = std::move(next);
		}
		const std::array<std::span<const std::uint32_t>, SurfacePasses> surfacePrograms{ programs.Light,
			programs.Reflections };
		for (std::size_t pass = 0; pass < SurfacePasses; ++pass)
		{
			if (surfacePrograms[pass].empty())
				continue;
			auto& surface = m_Surfaces[pass];
			auto next = std::make_shared<SurfacePipeline>();
			next->Device = m_Device;
			next->Handle = CreateComputePipeline(m_DeviceOwner, surface.Layout, surfacePrograms[pass],
				"vkCreateComputePipelines (probe surfaces)");
			if (surface.Pipeline)
				m_Timeline.Retire(std::move(surface.Pipeline));
			surface.Pipeline = std::move(next);
		}
		if (!programs.ViewVertex.empty())
			m_ViewVertex.assign(programs.ViewVertex.begin(), programs.ViewVertex.end());
		if (!programs.ViewFragment.empty())
			m_ViewFragment.assign(programs.ViewFragment.begin(), programs.ViewFragment.end());
		if (!programs.ViewVertex.empty() || !programs.ViewFragment.empty())
			BuildViewPipeline();
	}

	void VulkanProbes::UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth)
	{
		const std::array<VkFormat, 3> formats{ color, motion, depth };
		if (!m_Available || formats == m_SceneFormats)
			return;
		m_SceneFormats = formats;
		BuildViewPipeline();
	}

	void VulkanProbes::BuildViewPipeline()
	{
		if (m_SceneFormats[2] == VK_FORMAT_UNDEFINED || m_ViewVertex.empty() || m_ViewFragment.empty())
			return;
		auto next = std::make_shared<ViewPipeline>(m_DeviceOwner);
		const std::array<VkDescriptorSetLayout, 2> sets{ m_Bindless.GetBindlessLayout(), m_FrameLayout };
		const VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ViewConstants) };
		next->Handles.Layout = CreatePipelineLayout(m_DeviceOwner, sets, std::span(&range, 1), "probe view");
		const std::array<VkFormat, 2> colors{ m_SceneFormats[0], m_SceneFormats[1] };
		const std::array<VkPipelineColorBlendAttachmentState, 2> writes{ WriteColor(),
			WriteColor(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT) };
		GraphicsPipelineDesc pipeline;
		pipeline.Label = "probe view";
		pipeline.Layout = next->Handles.Layout;
		pipeline.VertexWords = m_ViewVertex;
		pipeline.FragmentWords = m_ViewFragment;
		pipeline.ColorFormats = colors;
		pipeline.ColorWrites = writes;
		// The spheres' own depth against the scene's (reverse-Z: nearer is larger).
		pipeline.DepthFormat = m_SceneFormats[2];
		pipeline.DepthTest = true;
		pipeline.DepthWrite = true;
		pipeline.DepthCompare = VK_COMPARE_OP_GREATER_OR_EQUAL;
		next->Handles.Pipeline = CreateGraphicsPipeline(m_DeviceOwner, pipeline);
		if (m_View)
			m_Timeline.Retire(std::move(m_View));
		m_View = std::move(next);
	}

	VulkanProbes::Plan VulkanProbes::PlanFrame(const Vec3& camera, const Vec3& forward, std::uint32_t cascades,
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
			// Centred a quarter of the grid's width ahead of the camera, as the voxel copy's levels are.
			const float ahead = 0.25f * static_cast<float>(Grid[0]) * spacing;
			const std::array<float, 3> focus{ camera.X + forward.X * ahead, camera.Y + forward.Y * ahead,
				camera.Z + forward.Z * ahead };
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

	void VulkanProbes::Submitted(const Plan& plan) noexcept
	{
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

	void VulkanProbes::RecordFirstUse(VkCommandBuffer commands) const
	{
		if (!m_FirstUse)
			return;
		m_FirstUse = false;
		const auto& vk = m_DeviceOwner.GetCommands();
		std::array<VkImageMemoryBarrier2KHR, 2> barriers{};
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
			barrier.image = index == 0 ? m_Irradiance.Handle : m_Distance.Handle;
			barrier.subresourceRange = ColorRange;
		}
		VkDependencyInfoKHR dependency{};
		dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
		dependency.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
		dependency.pImageMemoryBarriers = barriers.data();
		vk.PipelineBarrier2(commands, &dependency);
		const VkClearColorValue empty{};
		vkCmdClearColorImage(commands, m_Irradiance.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
		vkCmdClearColorImage(commands, m_Distance.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
	}

	void VulkanProbes::RecordClear(VkCommandBuffer commands) const
	{
		const auto& vk = m_DeviceOwner.GetCommands();
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		const VkClearColorValue empty{};
		vkCmdClearColorImage(commands, m_Irradiance.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
		vkCmdClearColorImage(commands, m_Distance.Handle, VK_IMAGE_LAYOUT_GENERAL, &empty, 1, &ColorRange);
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
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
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
		const bool traces = pass == SurfacePass::Reflections;
		const std::array<VkDescriptorSet, 4> sets{ bindless, frame, surface.Targets.at(slot), voxels };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, surface.Layout, 0, traces ? 4u : 3u, sets.data(),
			0, nullptr);
		vkCmdPushConstants(commands, surface.Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
		const std::uint32_t texels = traces ? SurfaceGroupSide : LightGroupTexels;
		vkCmdDispatch(commands, (extent.width + texels - 1) / texels, (extent.height + texels - 1) / texels, 1);
	}

	void VulkanProbes::RecordView(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
		const ViewConstants& constants) const
	{
		if (!m_Available || !m_View)
			return;
		const auto layout = m_View->Handles.Layout;
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_View->Handles.Pipeline);
		const std::array<VkDescriptorSet, 2> sets{ bindless, frame };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets.data(), 0, nullptr);
		vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
		vkCmdDraw(commands, 3, 1, 0, 0);
	}
}
