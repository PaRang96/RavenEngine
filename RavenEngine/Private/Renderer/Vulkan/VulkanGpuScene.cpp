#include "Renderer/Vulkan/VulkanGpuScene.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Visibility.hpp"
#include "Renderer/Vulkan/VulkanColorPipeline.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"
#include "Renderer/Vulkan/VulkanSkinning.hpp"
#include "Raven/ECS/Registry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace Raven
{
	namespace
	{
		// Bindings of the scene set; Shaders/GpuScene.hlsli names them.
		enum Binding : std::uint32_t
		{
			Objects = 0, Visible = 1, Materials = 2, Meshes = 3, Commands = 4, ObjectBytes = 5, Upload = 6,
			MaterialValues = 7, PreviousObjects = 8, PreviousPositions = 9, SkinnedVertices = 10, Placements = 11,
			PlacementBytes = 12, Motions = 13, HeldJoints = 14, Pyramid = 15, Seen = 16, Count = 17
		};

		struct CullConstants
		{
			// The view's planes, float4 each, at this byte offset of the upload ring.
			std::uint32_t PlaneOffset;
			std::uint32_t PlaneCount;
			std::uint32_t ObjectCount;
			// RAVEN_CULL_* (Shaders/Raven/Limits.hlsli): the view's CullKind.
			std::uint32_t Kind;
			// The view's LodTolerance.
			Vec3 Eye;
			float ErrorBase;
			float ErrorSlope;
			float SmallestSize;
			// The view's OcclusionPhase, and the late list's matrix in the ring and depth image size.
			std::uint32_t Phase;
			std::uint32_t OcclusionOffset;
			std::uint32_t DepthWidth;
			std::uint32_t DepthHeight;
		};

		// DepthPyramid.comp.hlsl's: the depth image's bindless element and size, the level its threads write, and what
		// it takes off every depth.
		struct PyramidConstants
		{
			std::uint32_t Depth;
			std::uint32_t Width;
			std::uint32_t Height;
			std::uint32_t FirstLevel;
			float Slack;
		};

		struct ScatterConstants
		{
			std::uint32_t SlotOffset;
			std::uint32_t RecordOffset;
			std::uint32_t RecordCount;
			// RAVEN_SCATTER_* (Shaders/Raven/Limits.hlsli).
			std::uint32_t Kind;
		};

		struct PlaceConstants
		{
			std::uint32_t ObjectCount;
			float Alpha;
			std::array<std::uint32_t, 2> Padding;
		};

		static_assert(sizeof(CullConstants) == 56 && sizeof(PlaceConstants) <= sizeof(CullConstants) &&
			sizeof(ScatterConstants) <= sizeof(CullConstants) && sizeof(PyramidConstants) <= sizeof(CullConstants));
		static_assert(sizeof(VkDrawIndexedIndirectCommand) == 20);

		constexpr VkPipelineStageFlags2KHR GeometryStages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT_KHR |
			VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT_KHR;




		template<typename T>
		std::span<const std::byte> Bytes(const std::vector<T>& values, std::size_t first = 0)
		{
			return std::as_bytes(std::span(values).subspan(first));
		}
	}

	VulkanGpuScene::VulkanGpuScene(const VulkanDevice& device, VulkanFrameTimeline& timeline,
		VkDescriptorSetLayout bindlessLayout, const ComputeWords& words)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get())
	{
		if (bindlessLayout == VK_NULL_HANDLE)
			throw std::invalid_argument("The GPU scene needs the bindless layout");
		try
		{
			std::array<VkDescriptorSetLayoutBinding, Count> bindings{};
			for (std::uint32_t binding = 0; binding < Count; ++binding)
			{
				bindings[binding].binding = binding;
				bindings[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				bindings[binding].descriptorCount = 1;
				bindings[binding].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
			}
			bindings[Objects].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
			bindings[Visible].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
			// The previous frame's transforms give motion vectors (docs/VisualQualityDesign.md, V-C).
			bindings[PreviousObjects].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
			// A skinned vertex comes from its own buffer, and moved by itself too (docs/SkeletalAnimationDesign.md, T6).
			bindings[Meshes].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
			// The LOD view finds the command that drew an instance (docs/CrowdsDesign.md, CR2).
			bindings[Commands].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
			bindings[PreviousPositions].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
			bindings[SkinnedVertices].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
			// Material shaders read their records and values (B0 contract 1).
			bindings[Materials].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
			bindings[MaterialValues].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
			VkDescriptorSetLayoutCreateInfo layoutInfo{};
			layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			layoutInfo.bindingCount = Count;
			layoutInfo.pBindings = bindings.data();
			CheckVulkanResult(vkCreateDescriptorSetLayout(m_Device, &layoutInfo, nullptr, &m_Layout),
				"vkCreateDescriptorSetLayout (GPU scene)");

			const VkPushConstantRange constants{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullConstants) };
			// Set 1 is the bindless set, which only the pyramid program reads (the depth image).
			const std::array<VkDescriptorSetLayout, 2> setLayouts{ m_Layout, bindlessLayout };
			VkPipelineLayoutCreateInfo pipelineLayout{};
			pipelineLayout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			pipelineLayout.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size());
			pipelineLayout.pSetLayouts = setLayouts.data();
			pipelineLayout.pushConstantRangeCount = 1;
			pipelineLayout.pPushConstantRanges = &constants;
			CheckVulkanResult(vkCreatePipelineLayout(m_Device, &pipelineLayout, nullptr, &m_PipelineLayout),
				"vkCreatePipelineLayout (GPU scene)");
			m_Pipelines = CreatePipelines(words);
			ReserveViews(1);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	void VulkanGpuScene::ReserveViews(std::uint32_t count)
	{
		m_Views.reserve(count);
		while (m_Views.size() < std::max<std::uint32_t>(count, 1))
		{
			ViewBuffers view;
			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Count * FrameSlots };
			VkDescriptorPoolCreateInfo poolInfo{};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.maxSets = FrameSlots;
			poolInfo.poolSizeCount = 1;
			poolInfo.pPoolSizes = &size;
			CheckVulkanResult(vkCreateDescriptorPool(m_Device, &poolInfo, nullptr, &view.Pool),
				"vkCreateDescriptorPool (GPU scene view)");
			std::array<VkDescriptorSetLayout, FrameSlots> layouts{};
			layouts.fill(m_Layout);
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = view.Pool;
			allocation.descriptorSetCount = FrameSlots;
			allocation.pSetLayouts = layouts.data();
			const VkResult result = vkAllocateDescriptorSets(m_Device, &allocation, view.Sets.data());
			if (result != VK_SUCCESS)
			{
				vkDestroyDescriptorPool(m_Device, view.Pool, nullptr);
				CheckVulkanResult(result, "vkAllocateDescriptorSets (GPU scene view)");
			}
			m_Views.push_back(std::move(view));
		}
	}

	VulkanGpuScene::~VulkanGpuScene()
	{
		Destroy();
	}

	struct VulkanGpuScene::ComputePipelines
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Scatter = VK_NULL_HANDLE;
		VkPipeline Place = VK_NULL_HANDLE;
		VkPipeline Cull = VK_NULL_HANDLE;
		VkPipeline CullLate = VK_NULL_HANDLE;
		VkPipeline Pyramid = VK_NULL_HANDLE;

		~ComputePipelines()
		{
			if (Pyramid != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Pyramid, nullptr);
			if (CullLate != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, CullLate, nullptr);
			if (Cull != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Cull, nullptr);
			if (Place != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Place, nullptr);
			if (Scatter != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Scatter, nullptr);
		}
	};

	std::shared_ptr<const VulkanGpuScene::ComputePipelines> VulkanGpuScene::CreatePipelines(const ComputeWords& words) const
	{
		auto pipelines = std::make_shared<ComputePipelines>();
		pipelines->Device = m_Device;
		pipelines->Scatter = CreateComputePipeline(m_DeviceOwner, m_PipelineLayout, words.Scatter,
			"vkCreateComputePipelines (scatter)");
		pipelines->Place = CreateComputePipeline(m_DeviceOwner, m_PipelineLayout, words.Place,
			"vkCreateComputePipelines (place)");
		pipelines->Cull = CreateComputePipeline(m_DeviceOwner, m_PipelineLayout, words.Cull,
			"vkCreateComputePipelines (cull)");
		pipelines->CullLate = CreateComputePipeline(m_DeviceOwner, m_PipelineLayout, words.CullLate,
			"vkCreateComputePipelines (late cull)");
		pipelines->Pyramid = CreateComputePipeline(m_DeviceOwner, m_PipelineLayout, words.Pyramid,
			"vkCreateComputePipelines (depth pyramid)");
		return pipelines;
	}

	void VulkanGpuScene::ReplacePipelines(const ComputeWords& words)
	{
		auto next = CreatePipelines(words);
		m_Timeline.Retire(std::move(m_Pipelines));
		m_Pipelines = std::move(next);
	}

	std::vector<ShaderBufferLayout> VulkanGpuScene::GetBufferLayouts(std::uint32_t set)
	{
		static_assert(sizeof(MeshEntry) == 64 && sizeof(MeshEntry::LodErrors) == sizeof(Vec4));
		using Indirect = VkDrawIndexedIndirectCommand;
		return {
			{ set, Objects, sizeof(GpuObjectData), { offsetof(GpuObjectData, WorldRows), offsetof(GpuObjectData, NormalToWorld),
				offsetof(GpuObjectData, Tint), offsetof(GpuObjectData, Group), offsetof(GpuObjectData, Material),
				offsetof(GpuObjectData, Flags), offsetof(GpuObjectData, Outline) } },
			{ set, Visible, sizeof(std::uint32_t), {} },
			{ set, Materials, sizeof(GpuMaterialData), { offsetof(GpuMaterialData, BaseColor), offsetof(GpuMaterialData, Textures),
				offsetof(GpuMaterialData, Samplers), offsetof(GpuMaterialData, Flags), offsetof(GpuMaterialData, ValueOffset),
				offsetof(GpuMaterialData, ValueCount), offsetof(GpuMaterialData, AlphaCutoff), offsetof(GpuMaterialData, Surface),
				offsetof(GpuMaterialData, Emissive), offsetof(GpuMaterialData, UvTransform) } },
			{ set, Meshes, sizeof(MeshEntry), { offsetof(MeshEntry, LodCount), offsetof(MeshEntry, VertexOffset),
				offsetof(MeshEntry, CommandIndex), offsetof(MeshEntry, Skin), offsetof(MeshEntry, Center),
				offsetof(MeshEntry, HalfExtent), offsetof(MeshEntry, SkinDetail), offsetof(MeshEntry, LodErrors) } },
			{ set, Commands, sizeof(Indirect), { offsetof(Indirect, indexCount), offsetof(Indirect, instanceCount),
				offsetof(Indirect, firstIndex), offsetof(Indirect, vertexOffset), offsetof(Indirect, firstInstance) } },
			// Material values are float4 elements (B0 contract 1).
			{ set, MaterialValues, sizeof(Vec4), {}, true },
			// Byte-address buffers: runtime arrays of uint.
			{ set, ObjectBytes, sizeof(std::uint32_t), {} },
			{ set, Binding::Upload, sizeof(std::uint32_t), {} },
			{ set, PreviousObjects, sizeof(GpuObjectData), { offsetof(GpuObjectData, WorldRows),
				offsetof(GpuObjectData, NormalToWorld), offsetof(GpuObjectData, Tint), offsetof(GpuObjectData, Group),
				offsetof(GpuObjectData, Material), offsetof(GpuObjectData, Flags), offsetof(GpuObjectData, Outline) } },
			{ set, PreviousPositions, sizeof(std::uint32_t), {} },
			{ set, SkinnedVertices, sizeof(std::uint32_t), {} },
			{ set, Binding::Placements, sizeof(GpuObjectPlacement), { offsetof(GpuObjectPlacement, OffsetRows),
				offsetof(GpuObjectPlacement, Motion), offsetof(GpuObjectPlacement, Flags), offsetof(GpuObjectPlacement, Joint),
				offsetof(GpuObjectPlacement, Padding) } },
			{ set, PlacementBytes, sizeof(std::uint32_t), {} },
			{ set, Binding::Motions, sizeof(GpuMotion), { offsetof(GpuMotion, FromRows), offsetof(GpuMotion, ToRows) } },
			{ set, Binding::HeldJoints, sizeof(Mat4), { 0 } },
			{ set, Binding::Pyramid, sizeof(float), {} },
			{ set, Binding::Seen, sizeof(std::uint32_t), {} },
		};
	}

	ShaderInterface VulkanGpuScene::GetScatterInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers = GetBufferLayouts(0);
		result.PushConstantOffsets = { offsetof(ScatterConstants, SlotOffset), offsetof(ScatterConstants, RecordOffset),
			offsetof(ScatterConstants, RecordCount), offsetof(ScatterConstants, Kind) };
		// RecordPrepare dispatches groups of 64 threads.
		result.LocalSize = { 64, 1, 1 };
		return result;
	}

	ShaderInterface VulkanGpuScene::GetPlaceInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers = GetBufferLayouts(0);
		result.PushConstantOffsets = { offsetof(PlaceConstants, ObjectCount), offsetof(PlaceConstants, Alpha),
			offsetof(PlaceConstants, Padding) };
		result.LocalSize = { 64, 1, 1 };
		return result;
	}

	ShaderInterface VulkanGpuScene::GetCullInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers = GetBufferLayouts(0);
		result.PushConstantOffsets = { offsetof(CullConstants, PlaneOffset), offsetof(CullConstants, PlaneCount),
			offsetof(CullConstants, ObjectCount), offsetof(CullConstants, Kind), offsetof(CullConstants, Eye),
			offsetof(CullConstants, ErrorBase), offsetof(CullConstants, ErrorSlope),
			offsetof(CullConstants, SmallestSize), offsetof(CullConstants, Phase), offsetof(CullConstants, OcclusionOffset),
			offsetof(CullConstants, DepthWidth), offsetof(CullConstants, DepthHeight) };
		result.LocalSize = { 64, 1, 1 };
		return result;
	}

	ShaderInterface VulkanGpuScene::GetPyramidInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers = GetBufferLayouts(0);
		result.Images = { { 1, 0, ShaderImageBinding::Kind::TextureArray } };
		result.PushConstantOffsets = { offsetof(PyramidConstants, Depth), offsetof(PyramidConstants, Width),
			offsetof(PyramidConstants, Height), offsetof(PyramidConstants, FirstLevel), offsetof(PyramidConstants, Slack) };
		result.LocalSize = { RAVEN_PYRAMID_GROUP, RAVEN_PYRAMID_GROUP, 1 };
		return result;
	}

	std::uint32_t VulkanGpuScene::PyramidLevelSize(std::uint32_t depth, std::uint32_t level) noexcept
	{
		return static_cast<std::uint32_t>((std::uint64_t{ depth } + (std::uint64_t{ 2 } << level) - 1) >> (level + 1));
	}

	std::uint64_t VulkanGpuScene::PyramidTexels(VkExtent2D extent) noexcept
	{
		std::uint64_t texels = 0;
		for (std::uint32_t level = 0; level < RAVEN_PYRAMID_LEVELS; ++level)
			texels += std::uint64_t{ PyramidLevelSize(extent.width, level) } * PyramidLevelSize(extent.height, level);
		return texels;
	}

	void VulkanGpuScene::Destroy() noexcept
	{
		m_Pipelines.reset();
		if (m_PipelineLayout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_PipelineLayout, nullptr);
		for (auto& view : m_Views)
			if (view.Pool != VK_NULL_HANDLE)
				vkDestroyDescriptorPool(m_Device, view.Pool, nullptr);
		m_Views.clear();
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_Layout, nullptr);
		m_PipelineLayout = VK_NULL_HANDLE;
		m_Layout = VK_NULL_HANDLE;
	}

	bool VulkanGpuScene::Reserve(Storage& storage, VkDeviceSize bytes, VkBufferUsageFlags usage)
	{
		bytes = std::max<VkDeviceSize>(bytes, 256);
		if (storage.Buffer && storage.Capacity >= bytes)
			return false;
		const auto capacity = std::max(bytes, storage.Capacity * 2);
		auto replacement = std::make_shared<const VulkanBuffer>(m_DeviceOwner, capacity,
			usage | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			VulkanBuffer::Mapping::DeviceLocal);
		// Submitted frames may still read the previous buffer (R3).
		if (storage.Buffer)
			m_Timeline.Retire(std::move(storage.Buffer));
		storage.Buffer = std::move(replacement);
		storage.Capacity = capacity;
		++m_BufferRevision;
		return true;
	}

	void VulkanGpuScene::PlanBlended(const RenderWorld::State& world, const MeshResolver& resolveMesh, const Mat4& view,
		const Mat4& viewProjection)
	{
		m_BlendEntries.clear();
		m_BlendSlots.clear();
		const auto* quad = world.Blended.empty() || !resolveMesh ? nullptr : resolveMesh(world.SpriteMesh);
		m_BlendMesh = quad ? quad->Ranges : VulkanMeshPool::Ranges{};
		if (!quad || m_BlendMesh.IndexCount == 0)
			return;
		const auto& local = quad->LocalBounds;
		// The culling planes in float, tested like Cull.comp.hlsl, and the view's depth row.
		std::array<std::array<float, 4>, 6> planes{};
		// The frustum outlives the reference to its planes.
		const ViewFrustum viewFrustum(viewProjection);
		const auto& frustum = viewFrustum.GetPlanes();
		for (std::size_t plane = 0; plane < planes.size(); ++plane)
			for (std::size_t component = 0; component < 4; ++component)
				planes[plane][component] = static_cast<float>(frustum[plane][component]);
		const std::array<float, 4> depthRow{ view(2, 0), view(2, 1), view(2, 2), view(2, 3) };
		// Signed integers and floats mapped to unsigned keys that sort in the same order.
		const auto ordered = [](std::int32_t value) { return static_cast<std::uint32_t>(value) ^ 0x80000000u; };
		const auto farFirst = [](float depth)
		{
			std::uint32_t bits;
			const float normalized = depth + 0.0f;
			std::memcpy(&bits, &normalized, sizeof(bits));
			bits = (bits & 0x80000000u) != 0 ? ~bits : bits | 0x80000000u;
			return ~bits;
		};
		m_BlendEntries.reserve(world.Blended.size());
		for (const auto slot : world.Blended)
		{
			const auto& object = world.Objects[slot];
			if ((object.Flags & GpuObjectHidden) != 0)
				continue;
			// The quad's bounds in the world; the rows are a finite affine model.
			const auto& rows = object.WorldRows;
			float center[3];
			float extent[3];
			for (std::size_t row = 0; row < 3; ++row)
			{
				center[row] = rows[row].X * local.Center.X + rows[row].Y * local.Center.Y + rows[row].Z * local.Center.Z +
					rows[row].W;
				extent[row] = std::abs(rows[row].X) * local.HalfExtent.X + std::abs(rows[row].Y) * local.HalfExtent.Y +
					std::abs(rows[row].Z) * local.HalfExtent.Z;
			}
			const float depth = -(depthRow[0] * center[0] + depthRow[1] * center[1] + depthRow[2] * center[2] + depthRow[3]);
			// A bound beyond float range cannot be tested or ordered; it draws nothing.
			if (!std::isfinite(depth) || !std::isfinite(extent[0] + extent[1] + extent[2]))
				continue;
			bool inside = true;
			for (const auto& p : planes)
			{
				const float distance = p[0] * center[0] + p[1] * center[1] + p[2] * center[2] + p[3];
				const float radius = std::abs(p[0]) * extent[0] + std::abs(p[1]) * extent[1] + std::abs(p[2]) * extent[2];
				// Keep touching bounds, with the GPU culling's relative tolerance.
				const float tolerance = 1.0e-4f * std::max(1.0f, std::max(std::abs(distance), radius));
				if (distance + radius < -tolerance)
				{
					inside = false;
					break;
				}
			}
			if (!inside)
				continue;
			const auto& source = world.Sources[slot];
			m_BlendEntries.push_back({ std::uint64_t{ ordered(source.SortLayer) } << 32 | ordered(source.SortOrder),
				std::uint64_t{ farFirst(depth) } << 32 | source.Sequence, slot });
		}
		std::sort(m_BlendEntries.begin(), m_BlendEntries.end(), [](const BlendEntry& left, const BlendEntry& right)
		{
			return left.Primary != right.Primary ? left.Primary < right.Primary : left.Secondary < right.Secondary;
		});
		m_BlendSlots.reserve(m_BlendEntries.size());
		for (const auto& entry : m_BlendEntries)
			m_BlendSlots.push_back(entry.Slot);
	}

	VulkanGpuScene::MeshEntry VulkanGpuScene::EntryOf(const DrawGroup& group, std::uint32_t command,
		const MeshResolver& resolveMesh) const
	{
		MeshEntry entry;
		entry.CommandIndex = command;
		// Released or replaced mesh data is retired, so these ranges outlive the frame (R3).
		if (const auto* mesh = resolveMesh ? resolveMesh(group.Key.Mesh) : nullptr)
		{
			entry.LodCount = mesh->LodCount;
			for (std::uint32_t lod = 1; lod < mesh->LodCount; ++lod)
				entry.LodErrors[lod - 1] = mesh->Lods[lod].Error;
			entry.VertexOffset = mesh->Ranges.VertexOffset;
			// W carries the group's vertex offset bound to culling (B0 contract 2).
			entry.Center = { mesh->LocalBounds.Center.X, mesh->LocalBounds.Center.Y, mesh->LocalBounds.Center.Z,
				group.OffsetBound };
			entry.HalfExtent = mesh->LocalBounds.HalfExtent;
		}
		return entry;
	}

	void VulkanGpuScene::PlanLayout(const RenderWorld::State& world, const MeshResolver& resolveMesh)
	{
		m_CommandGroups.clear();
		// Blended groups get no command: the CPU sorts their objects (B0 contract 4), and their mesh
		// table entries stay empty, so culling skips them.
		for (std::uint32_t group = 0; group < m_GroupSlots; ++group)
			if (world.Groups[group].Live && world.Groups[group].Key.Pipeline.Blend != DrawBlendAlpha)
				m_CommandGroups.push_back(group);
		std::stable_sort(m_CommandGroups.begin(), m_CommandGroups.end(), [&world](std::uint32_t left, std::uint32_t right)
		{
			return world.Groups[left].Key.Pipeline < world.Groups[right].Key.Pipeline;
		});
		m_CommandSprites.clear();
		m_Commands.clear();
		m_Ranges.clear();
		m_SkinnedGroups.clear();
		m_MeshTable.assign(m_GroupSlots, MeshEntry{});
		// Where the pipeline's meshes have their commands: a crowd's skins are thousands of groups of a few meshes.
		std::unordered_map<DrawGroupKey, std::uint32_t, DrawGroupKeyHash> commandOf;
		for (const auto index : m_CommandGroups)
		{
			const auto& group = world.Groups[index];
			auto entry = EntryOf(group, 0, resolveMesh);
			if (entry.LodCount == 0)
			{
				m_MeshTable[index] = entry;
				continue;
			}
			const auto command = static_cast<std::uint32_t>(m_Commands.size());
			const auto [found, added] = commandOf.try_emplace({ group.Key.Pipeline, group.Key.Mesh, 0 }, command);
			entry.CommandIndex = found->second;
			m_MeshTable[index] = entry;
			if (group.Key.Skin != 0)
				m_SkinnedGroups.push_back(index);
			if (!added)
				continue;
			const auto* mesh = resolveMesh(group.Key.Mesh);
			for (std::uint32_t lod = 0; lod < entry.LodCount; ++lod)
				m_Commands.push_back({ command, mesh->Lods[lod].FirstIndex, mesh->Lods[lod].IndexCount, entry.VertexOffset });
			if (m_Ranges.empty() || !(m_Ranges.back().Pipeline == group.Key.Pipeline))
				m_Ranges.push_back({ group.Key.Pipeline, command, 0 });
			m_Ranges.back().Count += entry.LodCount;
			m_CommandSprites.insert(m_CommandSprites.end(), entry.LodCount,
				group.Key.Pipeline.Kind == DrawKindSprite ? std::uint8_t{ 1 } : std::uint8_t{ 0 });
		}
		m_SpriteCommands = static_cast<std::uint32_t>(std::count(m_CommandSprites.begin(), m_CommandSprites.end(), 1));
	}

	void VulkanGpuScene::PlanSkins(const RenderWorld::State& world, const MeshResolver& resolveMesh,
		const VulkanSkinning& skinning)
	{
		for (const auto index : m_SkinnedGroups)
		{
			const auto& group = world.Groups[index];
			// Without a skin the object draws the mesh as stored, in the bind pose. The commands name the stored mesh either
			// way, so no pose changes them.
			auto entry = EntryOf(group, m_MeshTable[index].CommandIndex, resolveMesh);
			const auto pose = [&](const MeshBounds& bounds, std::uint32_t skin, std::uint32_t detail)
			{
				entry.Center = { bounds.Center.X, bounds.Center.Y, bounds.Center.Z, group.OffsetBound };
				entry.HalfExtent = bounds.HalfExtent;
				entry.Skin = skin;
				entry.SkinDetail = detail;
			};
			if (group.Key.IsShared())
			{
				const auto place = group.Key.GetPlace();
				if (const auto first = skinning.GetShared(place); first && entry.LodCount != 0)
				{
					const auto& shared = world.Skins.Shared[place];
					pose(shared.Bounds, RAVEN_SHARED_SKIN | (*first + 1), shared.VertexCount);
					// The LODs it was not skinned for are never picked: a simpler one always passes.
					for (std::uint32_t lod = 1; lod <= shared.FirstLod && lod < entry.LodCount; ++lod)
						entry.LodErrors[lod - 1] = 0.0f;
				}
			}
			else
			{
				const auto skin = world.SkinOfIndex[group.Key.Skin - 1];
				if (const auto* target = skinning.GetTarget(skin); target && entry.LodCount != 0)
					pose(world.Skins.Meshes[skin].Bounds, target->First + 1, target->Previous);
			}
			m_MeshTable[index] = entry;
		}
	}

	VkDeviceSize VulkanGpuScene::Plan(RenderWorld::State* world, const MeshResolver& resolveMesh, std::uint64_t meshRevision,
		const VulkanSkinning& skinning, const Mat4& view, const Mat4& viewProjection)
	{
		m_World = world;
		m_DirtySlots.clear();
		m_DirtyRecords.clear();
		m_DirtyPlacementSlots.clear();
		m_DirtyPlacementRecords.clear();
		m_UploadMotions = false;
		m_Places = false;
		m_BlendEntries.clear();
		m_BlendSlots.clear();
		m_BlendBase = 0;
		m_ObjectCount = world ? static_cast<std::uint32_t>(world->Objects.size()) : 0;
		m_OutlineCount = world ? world->OutlineCount : 0;
		m_GroupSlots = world ? static_cast<std::uint32_t>(world->Groups.size()) : 0;
		m_MaterialCount = world ? static_cast<std::uint32_t>(world->Materials.size()) : 0;
		m_MeshRevision = meshRevision;
		m_UploadMeshes = false;
		m_UploadTemplates = false;
		m_PlannedBytes = 0;
		if (!world)
		{
			m_CommandCount = 0;
			m_SpriteCommands = 0;
			// The next world is new to every copy.
			m_ChangedBounds.clear();
			m_ChangedAll = true;
			m_ChangedReplaced = true;
			m_BoundsKnown = false;
			return 0;
		}
		m_Full = m_PendingFull || world != m_UploadedWorld || world->Generation != m_UploadedGeneration ||
			VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData) > m_Objects.Capacity;
		// When at least half the objects changed, one copy of the whole array is cheaper than gathering
		// the changed records and scattering them on the GPU (docs/RenderingContentDesign.md, FD-27).
		m_AllObjects = m_Full || world->Dirty.size() * 2 >= m_ObjectCount;
		// The material table uploads whole when the buffer is new or must grow, and otherwise only its
		// changed slots (B0 contract 6).
		m_AllMaterials = m_Full || m_PendingMaterials ||
			VkDeviceSize{ m_MaterialCount } * sizeof(GpuMaterialData) > m_Materials.Capacity;
		m_MaterialSlots.clear();
		m_MaterialRecords.clear();
		// The values are small, so any change uploads them whole.
		m_UploadValues = m_Full || world->ValuesRevision != m_UploadedValuesRevision ||
			VkDeviceSize{ world->Values.size() } * sizeof(Vec4) > m_Values.Capacity;
		if (!m_AllMaterials)
			for (const auto slot : world->DirtyMaterials)
				if (slot < m_MaterialCount)
				{
					m_MaterialSlots.push_back(slot);
					m_MaterialRecords.push_back(world->Materials[slot]);
				}

		// The mesh table and the command order follow the groups (B0 contract 3): live groups get
		// commands, contiguous per pipeline, and each table entry names its command.
		m_SharedMeshesChanged = world->SharedLayoutRevision != m_UploadedSharedLayout || meshRevision != m_UploadedMeshRevision;
		const bool layoutChanged = m_Full || m_SharedMeshesChanged || world->LayoutRevision != m_UploadedLayout ||
			VkDeviceSize{ m_GroupSlots } * sizeof(MeshEntry) > m_Meshes.Capacity;
		if (layoutChanged)
			PlanLayout(*world, resolveMesh);
		PlanSkins(*world, resolveMesh, skinning);
		// Every pose moves its mesh's bounds, so the table uploads whole while anything is skinned.
		m_UploadMeshes = layoutChanged || !m_SkinnedGroups.empty();
		m_CommandCount = static_cast<std::uint32_t>(m_Commands.size());
		// The blended list follows the culled instance regions in Visible.
		for (auto& command : m_Commands)
			command.Objects = 0;
		for (const auto group : m_CommandGroups)
			if (m_MeshTable[group].LodCount != 0)
				m_Commands[m_MeshTable[group].CommandIndex].Objects += world->Groups[group].Count;
		for (const auto& command : m_Commands)
			m_BlendBase += m_Commands[command.First].Objects;
		PlanBlended(*world, resolveMesh, view, viewProjection);
		// Commands take consecutive instance regions sized by their groups' counts (G5): a view may draw every object of a
		// mesh at one LOD.
		m_UploadTemplates = layoutChanged || world->CountRevision != m_UploadedCounts ||
			VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand) > m_Templates.Capacity;
		if (m_UploadTemplates)
		{
			m_TemplateRecords.clear();
			std::uint32_t first = 0;
			for (const auto& command : m_Commands)
			{
				m_TemplateRecords.push_back({ command.IndexCount, 0, command.FirstIndex, command.VertexOffset, first });
				first += m_Commands[command.First].Objects;
			}
		}
		if (!m_AllObjects)
		{
			m_DirtySlots.reserve(world->Dirty.size());
			m_DirtyRecords.reserve(world->Dirty.size());
			for (const auto slot : world->Dirty)
				if (slot < m_ObjectCount)
				{
					m_DirtySlots.push_back(slot);
					m_DirtyRecords.push_back(world->Objects[slot]);
				}
		}
		PlanChanges(*world);
		// What follows a moving entity (docs/CrowdsDesign.md, section 18): the placements upload like the records, the
		// motions whole whenever any changed, and Place runs while any entity moves.
		m_AllPlacements = m_Full || world->DirtyPlacements.size() * 2 >= m_ObjectCount ||
			VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectPlacement) > m_Placements.Capacity;
		if (!m_AllPlacements)
			for (const auto slot : world->DirtyPlacements)
				if (slot < m_ObjectCount)
				{
					m_DirtyPlacementSlots.push_back(slot);
					m_DirtyPlacementRecords.push_back(world->Placements[slot]);
				}
		m_Places = world->MotionEntities.size() > world->FreeMotions.size();
		m_Alpha = world->Alpha;
		m_UploadMotions = m_Places && (m_Full || world->MotionsRevision != m_UploadedMotions ||
			VkDeviceSize{ world->Motions.size() } * sizeof(GpuMotion) > m_Motions.Capacity);
		const auto align = VulkanUploadRing::Align;
		VkDeviceSize bytes = align((m_AllMaterials ? VkDeviceSize{ m_MaterialCount } : m_MaterialRecords.size()) *
			sizeof(GpuMaterialData));
		if (m_UploadValues)
			bytes += align(world->Values.size() * sizeof(Vec4));
		if (m_UploadMeshes)
			bytes += align(m_MeshTable.size() * sizeof(MeshEntry));
		if (m_UploadTemplates)
			bytes += align(m_TemplateRecords.size() * sizeof(VkDrawIndexedIndirectCommand));
		if (m_AllObjects)
			bytes += align(VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData));
		else
			bytes += align(m_DirtySlots.size() * sizeof(std::uint32_t)) + align(m_DirtyRecords.size() * sizeof(GpuObjectData));
		bytes += align(m_BlendSlots.size() * sizeof(std::uint32_t));
		if (m_AllPlacements)
			bytes += align(VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectPlacement));
		else
			bytes += align(m_DirtyPlacementSlots.size() * sizeof(std::uint32_t)) +
				align(m_DirtyPlacementRecords.size() * sizeof(GpuObjectPlacement));
		if (m_UploadMotions)
			bytes += align(world->Motions.size() * sizeof(GpuMotion));
		if (m_Places)
			bytes += align(world->HeldJoints.size() * sizeof(Mat4));
		m_PlannedBytes = bytes;
		return bytes;
	}

	VulkanGpuScene::ChangedBounds VulkanGpuScene::BoundsOf(const GpuObjectData& object) const noexcept
	{
		ChangedBounds bounds{ { 1.0f, 1.0f, 1.0f }, { -1.0f, -1.0f, -1.0f } };
		if ((object.Flags & GpuObjectNoBounce) != 0 || object.Group >= m_MeshTable.size() ||
			m_MeshTable[object.Group].LodCount == 0)
			return bounds;
		// As Cull.comp.hlsl places it, with the material's vertex offset bound in Center.w (B0 contract 2).
		const auto& mesh = m_MeshTable[object.Group];
		const auto& rows = object.WorldRows;
		const auto place = [&](const Vec4& row)
		{
			return row.X * mesh.Center.X + row.Y * mesh.Center.Y + row.Z * mesh.Center.Z + row.W;
		};
		const auto reach = [&](const Vec4& row)
		{
			return std::abs(row.X) * mesh.HalfExtent.X + std::abs(row.Y) * mesh.HalfExtent.Y +
				std::abs(row.Z) * mesh.HalfExtent.Z + mesh.Center.W;
		};
		const Vec3 center{ place(rows[0]), place(rows[1]), place(rows[2]) };
		const Vec3 extent{ reach(rows[0]), reach(rows[1]), reach(rows[2]) };
		bounds.Min = { center.X - extent.X, center.Y - extent.Y, center.Z - extent.Z };
		bounds.Max = { center.X + extent.X, center.Y + extent.Y, center.Z + extent.Z };
		return bounds;
	}

	void VulkanGpuScene::PlanChanges(const RenderWorld::State& world)
	{
		m_ChangedBounds.clear();
		// A new world, a changed mesh, or a changed material (a texture arriving among them), changes what every
		// place holds.
		m_ChangedReplaced = m_Full || m_SharedMeshesChanged || m_AllMaterials || !m_MaterialSlots.empty();
		const auto isDirty = [&world](std::uint32_t slot) { return slot < world.DirtyFlags.size() && world.DirtyFlags[slot] != 0; };
		// The slots of characters whose pose moved, unless their object changed too, which lists them below.
		const auto moved = [&](auto&& visit)
		{
			for (const auto& skin : world.Skins.Meshes)
			{
				const auto index = ECS::Detail::EntityAccess::Index(skin.Entity);
				const auto slot = skin.Moved && index < world.SlotOfIndex.size() ? world.SlotOfIndex[index] :
					RenderWorld::State::NoSlot;
				if (slot < m_ObjectCount && world.Entities[slot] == skin.Entity && !isDirty(slot))
					visit(slot);
			}
		};
		// An object the copies leave out, now and before, changes nothing in them: a crowd's units move every frame.
		const auto concerns = [&](std::uint32_t slot)
		{
			return (world.Objects[slot].Flags & GpuObjectNoBounce) == 0 ||
				(slot < m_ObjectBounds.size() && m_ObjectBounds[slot].Min.X <= m_ObjectBounds[slot].Max.X);
		};
		auto changed = static_cast<std::size_t>(std::count_if(world.Dirty.begin(), world.Dirty.end(),
			[&](std::uint32_t slot) { return slot < m_ObjectCount && concerns(slot); }));
		moved([&](std::uint32_t slot) { changed += concerns(slot) ? 1 : 0; });
		// Too many to list: forget the boxes rather than spend the frame on them; the next listable frame
		// measures them again.
		if (changed > MaxListedChanges)
		{
			m_ChangedAll = true;
			m_BoundsKnown = false;
			return;
		}
		m_ChangedAll = m_ChangedReplaced || !m_BoundsKnown;
		if (m_ChangedAll)
		{
			m_ObjectBounds.resize(m_ObjectCount);
			for (std::uint32_t slot = 0; slot < m_ObjectCount; ++slot)
				m_ObjectBounds[slot] = BoundsOf(world.Objects[slot]);
			m_BoundsKnown = true;
			return;
		}
		const auto add = [this](const ChangedBounds& bounds)
		{
			if (bounds.Min.X <= bounds.Max.X)
				m_ChangedBounds.push_back(bounds);
		};
		// Removed objects: the slots past the count are gone, and whatever moved into a freed slot is dirty.
		for (std::size_t slot = m_ObjectCount; slot < m_ObjectBounds.size(); ++slot)
			add(m_ObjectBounds[slot]);
		m_ObjectBounds.resize(m_ObjectCount, ChangedBounds{ { 1.0f, 1.0f, 1.0f }, { -1.0f, -1.0f, -1.0f } });
		const auto change = [&](std::uint32_t slot)
		{
			add(m_ObjectBounds[slot]);
			m_ObjectBounds[slot] = BoundsOf(world.Objects[slot]);
			add(m_ObjectBounds[slot]);
		};
		for (const auto slot : world.Dirty)
			if (slot < m_ObjectCount && concerns(slot))
				change(slot);
		moved(change);
	}

	void VulkanGpuScene::Upload(std::size_t slotIndex, VulkanUploadRing& ring, const VulkanSkinning& skinning,
		VkExtent2D depthExtent)
	{
		auto& slot = m_Slots.at(slotIndex);
		slot.ReadbackGroups = 0;
		if (!m_World)
			return;
		ReserveBuffers(slot, skinning, depthExtent);
		PushRecords(slot, ring);
		WriteSets(slotIndex);
	}

	void VulkanGpuScene::ReserveBuffers(Slot& slot, const VulkanSkinning& skinning, VkExtent2D depthExtent)
	{
		// Rebuilt every frame, so replacing them needs no copy.
		for (auto& view : m_Views)
		{
			Reserve(view.Visible, (VkDeviceSize{ m_BlendBase } + m_BlendSlots.size()) * sizeof(std::uint32_t), 0);
			Reserve(view.Commands, VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand),
				VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
		}
		if (Reserve(m_Values, VkDeviceSize{ m_World->Values.size() } * sizeof(Vec4), 0))
			m_UploadedValuesRevision = ~0ull;
		// Plan uploads these whenever they must grow; a replaced one is forgotten until committed.
		if (Reserve(m_Meshes, VkDeviceSize{ m_GroupSlots } * sizeof(MeshEntry), 0))
			m_UploadedLayout = ~0ull;
		if (Reserve(m_Templates, VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand),
			VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
			m_UploadedCounts = ~0ull;
		// Plan chose a full upload whenever these must grow.
		// The object records are copied to the previous transforms each frame.
		const bool objectsReplaced = Reserve(m_Objects, VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData),
			VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
		if (objectsReplaced)
			m_PendingFull = true;
		const bool previousReplaced = Reserve(m_Previous, VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData), 0);
		// The previous transforms are last frame's records, copied before this frame's upload replaces them;
		// a new buffer or a new world has none, so they become this frame's (no motion).
		slot.PreviousAfterUpload = objectsReplaced || previousReplaced || m_Full;
		if (Reserve(m_Materials, VkDeviceSize{ m_MaterialCount } * sizeof(GpuMaterialData), 0))
			m_PendingMaterials = true;
		// Plan chose a whole upload whenever these must grow.
		Reserve(m_Placements, VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectPlacement), 0);
		if (Reserve(m_Motions, VkDeviceSize{ m_World->Motions.size() } * sizeof(GpuMotion), 0))
			m_UploadedMotions = ~0ull;
		Reserve(m_HeldJoints, VkDeviceSize{ m_World->HeldJoints.size() } * sizeof(Mat4), 0);
		// Occlusion culling's (docs/CrowdsDesign.md, section 21): each frame builds the pyramid anew, and a new buffer's marks
		// only send objects to the other list, so neither needs filling.
		Reserve(m_Pyramid, VkDeviceSize{ PyramidTexels(depthExtent) } * sizeof(float), 0);
		Reserve(m_Seen, VkDeviceSize{ m_ObjectCount } * sizeof(std::uint32_t), 0);
		if (m_PreviousPositions != skinning.GetPreviousPositions())
		{
			// Skinning retires the one it replaced.
			m_PreviousPositions = skinning.GetPreviousPositions();
			++m_BufferRevision;
		}
		if (m_SkinnedVertices != skinning.GetVertices())
		{
			// Their pool grew.
			m_SkinnedVertices = skinning.GetVertices();
			++m_BufferRevision;
		}
		// The camera's commands, then the late list's (RecordReadback).
		const VkDeviceSize readbackBytes = std::max<VkDeviceSize>(256,
			2 * VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand));
		if (!slot.Readback || slot.Readback->GetSize() < readbackBytes)
		{
			// The slot's previous frame has completed, so its readback buffer is idle.
			slot.Readback = std::make_shared<const VulkanBuffer>(m_DeviceOwner, readbackBytes * 2,
				VK_BUFFER_USAGE_TRANSFER_DST_BIT, VulkanBuffer::Mapping::Persistent);
		}
	}

	void VulkanGpuScene::PushRecords(Slot& slot, VulkanUploadRing& ring) const
	{
		slot.MeshOffset = m_UploadMeshes ? ring.Push(Bytes(m_MeshTable)) : 0;
		slot.TemplateOffset = m_UploadTemplates ? ring.Push(Bytes(m_TemplateRecords)) : 0;
		auto* world = m_World;
		slot.ValuesOffset = m_UploadValues ? ring.Push(std::span(reinterpret_cast<const std::byte*>(world->Values.data()),
			world->Values.size() * sizeof(Vec4))) : 0;
		slot.BlendOffset = m_BlendSlots.empty() ? 0 : ring.Push(Bytes(m_BlendSlots));
		slot.MaterialOffset = m_AllMaterials ? ring.Push(std::span(reinterpret_cast<const std::byte*>(world->Materials.data()),
			std::size_t{ m_MaterialCount } * sizeof(GpuMaterialData))) : ring.Push(Bytes(m_MaterialRecords));
		if (m_AllObjects)
		{
			slot.ObjectOffset = ring.Push(Bytes(world->Objects));
			slot.SlotOffset = 0;
		}
		else
		{
			slot.SlotOffset = ring.Push(Bytes(m_DirtySlots));
			slot.ObjectOffset = ring.Push(Bytes(m_DirtyRecords));
		}
		if (m_AllPlacements)
		{
			slot.PlacementOffset = ring.Push(std::span(reinterpret_cast<const std::byte*>(world->Placements.data()),
				std::size_t{ m_ObjectCount } * sizeof(GpuObjectPlacement)));
			slot.PlacementSlotOffset = 0;
		}
		else
		{
			slot.PlacementSlotOffset = ring.Push(Bytes(m_DirtyPlacementSlots));
			slot.PlacementOffset = ring.Push(Bytes(m_DirtyPlacementRecords));
		}
		slot.MotionOffset = m_UploadMotions ? ring.Push(Bytes(world->Motions)) : 0;
		slot.HeldOffset = m_Places && !world->HeldJoints.empty() ? ring.Push(Bytes(world->HeldJoints)) : 0;
		slot.Ring = ring.Get();
	}

	void VulkanGpuScene::WriteSets(std::size_t slotIndex)
	{
		auto& slot = m_Slots[slotIndex];
		// The slot's previous frame has completed, so its sets are not in use. Every view's set names the
		// world's buffers and its own visible list and commands; it is rewritten only when one of them (Reserve
		// bumps the revision), or the slot's ring, was replaced since the slot last wrote it.
		const bool ringStale = slot.RingStale;
		for (auto& view : m_Views)
		{
			if (!ringStale && view.WrittenRevision[slotIndex] == m_BufferRevision)
				continue;
			view.WrittenRevision[slotIndex] = m_BufferRevision;
			const std::array<VkDescriptorBufferInfo, Count> buffers
			{
				VkDescriptorBufferInfo{ m_Objects.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ view.Visible.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Materials.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Meshes.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ view.Commands.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Objects.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ slot.Ring, 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Values.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Previous.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_PreviousPositions->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_SkinnedVertices, 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Placements.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Placements.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Motions.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_HeldJoints.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Pyramid.Buffer->Get(), 0, VK_WHOLE_SIZE },
				VkDescriptorBufferInfo{ m_Seen.Buffer->Get(), 0, VK_WHOLE_SIZE }
			};
			std::array<VkWriteDescriptorSet, Count> writes{};
			for (std::uint32_t binding = 0; binding < Count; ++binding)
			{
				writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[binding].dstSet = view.Sets[slotIndex];
				writes[binding].dstBinding = binding;
				writes[binding].descriptorCount = 1;
				writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[binding].pBufferInfo = &buffers[binding];
			}
			vkUpdateDescriptorSets(m_Device, Count, writes.data(), 0, nullptr);
		}
		slot.RingStale = false;
	}

	void VulkanGpuScene::RecordPrepare(VkCommandBuffer commands, std::size_t slotIndex, std::span<const CullView> views) const
	{
		if (!Prepares())
			return;
		for (const auto& view : views)
			if (view.View >= m_Views.size())
				throw std::out_of_range("Culling a GPU scene view that was never reserved");
		const auto& slot = m_Slots.at(slotIndex);
		const auto& camera = m_Views[CameraView];
		const auto& vk = m_DeviceOwner.GetCommands();
		// Earlier frames on this queue may still read or write these buffers; fragment programs read the material records.
		RecordMemoryBarrier(vk, commands, GeometryStages | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR |
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
			VK_ACCESS_2_SHADER_WRITE_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COPY_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT_KHR |
			VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		const auto copy = [commands, &slot](VkDeviceSize offset, const Storage& storage, VkDeviceSize target, VkDeviceSize bytes)
		{
			if (bytes == 0)
				return;
			const VkBufferCopy region{ offset, target, bytes };
			vkCmdCopyBuffer(commands, slot.Ring, storage.Buffer->Get(), 1, &region);
		};
		const VkDeviceSize objectBytes = VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData);
		const auto keepPrevious = [&]
		{
			const VkBufferCopy region{ 0, 0, objectBytes };
			vkCmdCopyBuffer(commands, m_Objects.Buffer->Get(), m_Previous.Buffer->Get(), 1, &region);
		};
		if (!slot.PreviousAfterUpload && objectBytes != 0)
		{
			// Last frame's records become the previous transforms before the upload overwrites them.
			keepPrevious();
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COPY_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | GeometryStages,
				VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		}
		const VkDeviceSize commandBytes = VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand);
		if (m_UploadMeshes)
			copy(slot.MeshOffset, m_Meshes, 0, m_MeshTable.size() * sizeof(MeshEntry));
		if (m_UploadTemplates)
			// New templates are kept for later frames.
			copy(slot.TemplateOffset, m_Templates, 0, commandBytes);
		for (const auto& cull : views)
		{
			const auto& view = m_Views[cull.View];
			// Cull accumulates instance counts, so each view's commands start from the templates every frame:
			// new ones straight from the ring.
			if (m_UploadTemplates)
				copy(slot.TemplateOffset, view.Commands, 0, commandBytes);
			else if (commandBytes != 0)
			{
				const VkBufferCopy region{ 0, 0, commandBytes };
				vkCmdCopyBuffer(commands, m_Templates.Buffer->Get(), view.Commands.Buffer->Get(), 1, &region);
			}
		}
		// The blended sprites' order, after the regions culling fills in the camera's list.
		copy(slot.BlendOffset, camera.Visible, VkDeviceSize{ m_BlendBase } * sizeof(std::uint32_t),
			m_BlendSlots.size() * sizeof(std::uint32_t));
		if (m_UploadValues)
			copy(slot.ValuesOffset, m_Values, 0, VkDeviceSize{ m_World->Values.size() } * sizeof(Vec4));
		if (m_AllMaterials)
			copy(slot.MaterialOffset, m_Materials, 0, VkDeviceSize{ m_MaterialCount } * sizeof(GpuMaterialData));
		else if (!m_MaterialSlots.empty())
		{
			// A changed material copies its one record (B0 contract 6).
			std::vector<VkBufferCopy> regions;
			regions.reserve(m_MaterialSlots.size());
			for (std::size_t index = 0; index < m_MaterialSlots.size(); ++index)
				regions.push_back({ slot.MaterialOffset + index * sizeof(GpuMaterialData),
					VkDeviceSize{ m_MaterialSlots[index] } * sizeof(GpuMaterialData), sizeof(GpuMaterialData) });
			vkCmdCopyBuffer(commands, slot.Ring, m_Materials.Buffer->Get(), static_cast<std::uint32_t>(regions.size()),
				regions.data());
		}
		if (m_AllObjects)
			copy(slot.ObjectOffset, m_Objects, 0, VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectData));
		if (m_AllPlacements)
			copy(slot.PlacementOffset, m_Placements, 0, VkDeviceSize{ m_ObjectCount } * sizeof(GpuObjectPlacement));
		if (m_UploadMotions)
			copy(slot.MotionOffset, m_Motions, 0, VkDeviceSize{ m_World->Motions.size() } * sizeof(GpuMotion));
		if (m_Places)
			copy(slot.HeldOffset, m_HeldJoints, 0, VkDeviceSize{ m_World->HeldJoints.size() } * sizeof(Mat4));

		// Scatter writes only the world's objects, which every view's set names.
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_PipelineLayout, 0, 1,
			&camera.Sets[slotIndex], 0, nullptr);
		const bool scattersObjects = !m_AllObjects && !m_DirtySlots.empty();
		if (scattersObjects)
		{
			const ScatterConstants scatter{ static_cast<std::uint32_t>(slot.SlotOffset),
				static_cast<std::uint32_t>(slot.ObjectOffset), static_cast<std::uint32_t>(m_DirtySlots.size()),
				RAVEN_SCATTER_OBJECTS };
			vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Scatter);
			vkCmdPushConstants(commands, m_PipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(scatter), &scatter);
			// Eight threads per record, one per 16 bytes.
			vkCmdDispatch(commands, (static_cast<std::uint32_t>(m_DirtySlots.size()) * 8 + 63) / 64, 1, 1);
		}
		if (!m_AllPlacements && !m_DirtyPlacementSlots.empty())
		{
			// One program writes both kinds of record, so the second dispatch waits for the first: each writes only its
			// own buffer, but the program could write either (found by synchronization validation in the Battle,
			// docs/CrowdsDesign.md, section 21). Both are small.
			if (scattersObjects)
				RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
					VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
			const ScatterConstants scatter{ static_cast<std::uint32_t>(slot.PlacementSlotOffset),
				static_cast<std::uint32_t>(slot.PlacementOffset), static_cast<std::uint32_t>(m_DirtyPlacementSlots.size()),
				RAVEN_SCATTER_PLACEMENTS };
			vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Scatter);
			vkCmdPushConstants(commands, m_PipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(scatter), &scatter);
			vkCmdDispatch(commands, (static_cast<std::uint32_t>(m_DirtyPlacementSlots.size()) * 8 + 63) / 64, 1, 1);
		}
		// Fragment programs read the copied material records and values (found by synchronization validation in the
		// Puzzle, V10 exit check).
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT_KHR |
				VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		// What moves between steps is drawn where the frame finds it (docs/CrowdsDesign.md, section 18), before culling
		// and drawing read the records.
		if (m_Places && m_ObjectCount != 0)
		{
			const PlaceConstants place{ m_ObjectCount, m_Alpha, {} };
			vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Place);
			vkCmdPushConstants(commands, m_PipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(place), &place);
			vkCmdDispatch(commands, (m_ObjectCount + 63) / 64, 1, 1);
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR | GeometryStages | VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
				VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR | VK_ACCESS_2_TRANSFER_READ_BIT_KHR);
		}

		if (m_ObjectCount != 0 && m_CommandCount != 0 && !views.empty())
		{
			// The views' lists and commands are separate buffers, so their dispatches need no barrier
			// between them. A late list waits for the early list's depth (RecordOcclusion).
			vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Cull);
			for (const auto& view : views)
				if (view.Phase != OcclusionPhase::Late)
					RecordCull(commands, slotIndex, view, {});
		}
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			GeometryStages | VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
			VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_READ_BIT_KHR);
		if (slot.PreviousAfterUpload && objectBytes != 0)
		{
			// Without last frame's records, this frame's are the previous transforms too.
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
				VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
				VK_ACCESS_2_TRANSFER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
			keepPrevious();
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, GeometryStages,
				VK_ACCESS_2_SHADER_READ_BIT_KHR);
		}
	}

	void VulkanGpuScene::RecordCull(VkCommandBuffer commands, std::size_t slotIndex, const CullView& view,
		VkExtent2D depthExtent) const
	{
		const CullConstants cull{ static_cast<std::uint32_t>(view.PlaneOffset), view.PlaneCount, m_ObjectCount,
			static_cast<std::uint32_t>(view.Kind), view.Tolerance.Eye, view.Tolerance.Base, view.Tolerance.Slope,
			view.Tolerance.SmallestSize, static_cast<std::uint32_t>(view.Phase),
			static_cast<std::uint32_t>(view.OcclusionOffset), depthExtent.width, depthExtent.height };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_PipelineLayout, 0, 1,
			&m_Views[view.View].Sets[slotIndex], 0, nullptr);
		vkCmdPushConstants(commands, m_PipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(cull), &cull);
		vkCmdDispatch(commands, (m_ObjectCount + 63) / 64, 1, 1);
	}

	void VulkanGpuScene::RecordOcclusion(VkCommandBuffer commands, std::size_t slotIndex, VkDescriptorSet bindless,
		const Occlusion& occlusion) const
	{
		if (!Prepares() || m_ObjectCount == 0 || m_CommandCount == 0)
			return;
		if (occlusion.Late.View >= m_Views.size() || occlusion.Late.Phase != OcclusionPhase::Late ||
			VkDeviceSize{ PyramidTexels(occlusion.Extent) } * sizeof(float) > m_Pyramid.Capacity)
			throw std::invalid_argument("Occlusion culling needs a reserved late list and a pyramid for its depth");
		const auto& vk = m_DeviceOwner.GetCommands();
		// The early list read the marks the late list rewrites, and an earlier frame's late list read the pyramid.
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		const std::array sets{ m_Views[CameraView].Sets[slotIndex], bindless };
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_PipelineLayout, 0,
			static_cast<std::uint32_t>(sets.size()), sets.data(), 0, nullptr);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->Pyramid);
		// Two dispatches of five levels each: the first from the depth image, the second from the first's last level.
		static_assert(RAVEN_PYRAMID_LEVELS == 2 * RAVEN_PYRAMID_LEVELS_PER_DISPATCH);
		for (std::uint32_t first = 0; first < RAVEN_PYRAMID_LEVELS; first += RAVEN_PYRAMID_LEVELS_PER_DISPATCH)
		{
			const PyramidConstants pyramid{ occlusion.Depth, occlusion.Extent.width, occlusion.Extent.height, first,
				occlusion.Slack };
			vkCmdPushConstants(commands, m_PipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pyramid), &pyramid);
			// One thread for each texel of the level it writes.
			const auto groups = [first](std::uint32_t depth)
			{
				return (PyramidLevelSize(depth, first) + RAVEN_PYRAMID_GROUP - 1) / RAVEN_PYRAMID_GROUP;
			};
			vkCmdDispatch(commands, groups(occlusion.Extent.width), groups(occlusion.Extent.height), 1);
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		}
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipelines->CullLate);
		RecordCull(commands, slotIndex, occlusion.Late, occlusion.Extent);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			GeometryStages | VK_PIPELINE_STAGE_2_COPY_BIT_KHR,
			VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT_KHR | VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_READ_BIT_KHR);
	}

	void VulkanGpuScene::RecordDraw(VkCommandBuffer commands, std::size_t slotIndex, std::uint32_t viewIndex,
		const PipelineFor& pipelineFor, VkDescriptorSet textures, VkDescriptorSet frame, VkBuffer vertices,
		VkBuffer indices, std::optional<std::uint32_t> pushedView) const
	{
		if (!m_World || m_CommandCount == 0)
			return;
		const auto& view = m_Views.at(viewIndex);
		const VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(commands, 0, 1, &vertices, &offset);
		vkCmdBindIndexBuffer(commands, indices, 0, VK_INDEX_TYPE_UINT32);
		// One command per group, one draw per pipeline range; groups with nothing visible have zero
		// instances (Q4). Every lit pipeline shares one layout, so the sets bind with each pipeline.
		const VulkanColorPipeline* bound = nullptr;
		for (const auto& range : m_Ranges)
		{
			const auto* pipeline = pipelineFor(range.Pipeline);
			if (!pipeline)
				continue;
			if (pipeline != bound)
			{
				pipeline->Bind(commands, textures);
				pipeline->BindFrame(commands, frame);
				pipeline->BindScene(commands, view.Sets.at(slotIndex));
				pipeline->PushView(commands, pushedView.value_or(viewIndex));
				bound = pipeline;
			}
			vkCmdDrawIndexedIndirect(commands, view.Commands.Buffer->Get(),
				VkDeviceSize{ range.First } * sizeof(VkDrawIndexedIndirectCommand), range.Count,
				sizeof(VkDrawIndexedIndirectCommand));
		}
	}

	void VulkanGpuScene::RecordBlended(VkCommandBuffer commands, std::size_t slotIndex, const VulkanColorPipeline& pipeline,
		VkDescriptorSet textures, VkDescriptorSet frame, VkBuffer vertices, VkBuffer indices) const
	{
		if (!m_World || m_BlendSlots.empty())
			return;
		const VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(commands, 0, 1, &vertices, &offset);
		vkCmdBindIndexBuffer(commands, indices, 0, VK_INDEX_TYPE_UINT32);
		pipeline.Bind(commands, textures);
		pipeline.BindFrame(commands, frame);
		pipeline.BindScene(commands, m_Views[CameraView].Sets.at(slotIndex));
		pipeline.PushView(commands, CameraView);
		// Instances draw in order, so one draw keeps the back-to-front order exactly.
		vkCmdDrawIndexed(commands, m_BlendMesh.IndexCount, static_cast<std::uint32_t>(m_BlendSlots.size()),
			m_BlendMesh.FirstIndex, m_BlendMesh.VertexOffset, m_BlendBase);
	}

	void VulkanGpuScene::RecordReadback(VkCommandBuffer commands, std::size_t slotIndex,
		std::optional<std::uint32_t> lateView) const
	{
		if (!m_World || m_CommandCount == 0)
			return;
		const auto& slot = m_Slots.at(slotIndex);
		const VkDeviceSize bytes = VkDeviceSize{ m_CommandCount } * sizeof(VkDrawIndexedIndirectCommand);
		const VkBufferCopy region{ 0, 0, bytes };
		vkCmdCopyBuffer(commands, m_Views[CameraView].Commands.Buffer->Get(), slot.Readback->Get(), 1, &region);
		// The late list's after the camera's, in the half Upload sized for it.
		if (lateView)
		{
			const VkBufferCopy late{ 0, bytes, bytes };
			vkCmdCopyBuffer(commands, m_Views.at(*lateView).Commands.Buffer->Get(), slot.Readback->Get(), 1, &late);
		}
		RecordMemoryBarrier(m_DeviceOwner.GetCommands(), commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_HOST_BIT_KHR, VK_ACCESS_2_HOST_READ_BIT_KHR);
	}

	void VulkanGpuScene::Commit(std::size_t slotIndex, bool readBack, bool lateReadBack) noexcept
	{
		if (!m_World)
			return;
		auto& slot = m_Slots.at(slotIndex);
		slot.ReadbackGroups = readBack ? m_CommandCount : 0;
		slot.ReadbackLate = readBack && lateReadBack;
		try
		{
			slot.ReadbackSprites = m_CommandSprites;
		}
		catch (...)
		{
			// Without the mask the next read counts nothing rather than miscounting.
			slot.ReadbackGroups = 0;
		}
		m_UploadedWorld = m_World;
		m_UploadedGeneration = m_World->Generation;
		// Only a frame that recorded its copies holds them; one without objects copied nothing.
		if (Prepares())
		{
			if (m_UploadValues)
				m_UploadedValuesRevision = m_World->ValuesRevision;
			m_PendingMaterials = false;
			m_UploadedLayout = m_World->LayoutRevision;
			m_UploadedSharedLayout = m_World->SharedLayoutRevision;
			m_UploadedCounts = m_World->CountRevision;
			m_UploadedMeshRevision = m_MeshRevision;
			if (m_UploadMotions)
				m_UploadedMotions = m_World->MotionsRevision;
		}
		m_PendingFull = false;
		m_World->CommitChanges();
	}

	std::uint32_t VulkanGpuScene::ReadVisible(std::size_t slotIndex) const noexcept
	{
		const auto& slot = m_Slots.at(slotIndex);
		if (!slot.Readback || slot.ReadbackGroups == 0)
			return 0;
		std::uint32_t visible = 0;
		const auto* mapped = slot.Readback->GetMapped();
		const std::size_t lists = slot.ReadbackLate ? 2 : 1;
		for (std::size_t list = 0; list < lists; ++list)
			for (std::uint32_t group = 0; group < slot.ReadbackGroups && group < slot.ReadbackSprites.size(); ++group)
			{
				if (slot.ReadbackSprites[group])
					continue;
				VkDrawIndexedIndirectCommand command;
				std::memcpy(&command, mapped + (list * slot.ReadbackGroups + group) * sizeof(command), sizeof(command));
				visible += command.instanceCount;
			}
		return visible;
	}
}
