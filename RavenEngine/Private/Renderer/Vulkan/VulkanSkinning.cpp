#include "Renderer/Vulkan/VulkanSkinning.hpp"

#include "Raven/Core/DataError.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"
#include "Renderer/Vulkan/VulkanUploadBatch.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace Raven
{
	namespace
	{
		// The program reads the vertices by these offsets.
		static_assert(RAVEN_VERTEX_STRIDE == sizeof(ColorVertex) && RAVEN_VERTEX_POSITION == offsetof(ColorVertex, Position) &&
			RAVEN_VERTEX_NORMAL == offsetof(ColorVertex, Normal) && RAVEN_VERTEX_TANGENT == offsetof(ColorVertex, Tangent));

		// Bindings of Skinning.comp.hlsl's set.
		enum Binding : std::uint32_t { VertexPool = 0, SkinPool = 1, Ring = 2, PreviousPositions = 3, Skinned = 4, Count = 5 };

		// Skinning.comp.hlsl's push constants.
		struct SkinningConstants
		{
			std::uint32_t MeshOffset = 0;
			std::uint32_t GroupOffset = 0;
			std::uint32_t GroupCount = 0;
			std::uint32_t Padding = 0;
		};
		constexpr VkDeviceSize PreviousStride = sizeof(Vec3);
		static_assert(PreviousStride == 12);
	}

	struct VulkanSkinning::Pipeline
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Handle = VK_NULL_HANDLE;

		~Pipeline()
		{
			if (Handle != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Handle, nullptr);
		}
	};

	VulkanSkinning::Vertices::Vertices(VulkanMeshPool& pool, VulkanUploadBatch& uploads, std::uint32_t count)
		: Pool(pool), Count(count), First(pool.ReserveSkinned(uploads, count))
	{
	}

	VulkanSkinning::Vertices::~Vertices()
	{
		Pool.FreeSkinned(First, Count);
	}

	VulkanSkinning::VulkanSkinning(const VulkanDevice& device, VulkanFrameTimeline& timeline, VulkanMeshPool& pool,
		std::span<const std::uint32_t> words)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Pool(pool), m_Device(device.Get())
	{
		try
		{
			std::array<VkDescriptorSetLayoutBinding, Count> bindings{};
			for (std::uint32_t binding = 0; binding < Count; ++binding)
				bindings[binding] = { binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
			VkDescriptorSetLayoutCreateInfo setLayout{};
			setLayout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			setLayout.bindingCount = Count;
			setLayout.pBindings = bindings.data();
			CheckCreation(vkCreateDescriptorSetLayout(m_Device, &setLayout, nullptr, &m_SetLayout), m_SetLayout,
				"vkCreateDescriptorSetLayout (skinning)");
			const VkPushConstantRange constants{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkinningConstants) };
			VkPipelineLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			layout.setLayoutCount = 1;
			layout.pSetLayouts = &m_SetLayout;
			layout.pushConstantRangeCount = 1;
			layout.pPushConstantRanges = &constants;
			CheckCreation(vkCreatePipelineLayout(m_Device, &layout, nullptr, &m_Layout), m_Layout,
				"vkCreatePipelineLayout (skinning)");

			const VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, Count * FrameSlots };
			VkDescriptorPoolCreateInfo poolInfo{};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.maxSets = FrameSlots;
			poolInfo.poolSizeCount = 1;
			poolInfo.pPoolSizes = &size;
			CheckCreation(vkCreateDescriptorPool(m_Device, &poolInfo, nullptr, &m_Descriptors), m_Descriptors,
				"vkCreateDescriptorPool (skinning)");
			std::array<VkDescriptorSetLayout, FrameSlots> layouts{};
			layouts.fill(m_SetLayout);
			VkDescriptorSetAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			allocation.descriptorPool = m_Descriptors;
			allocation.descriptorSetCount = FrameSlots;
			allocation.pSetLayouts = layouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &allocation, m_Sets.data()),
				"vkAllocateDescriptorSets (skinning)");
			// The scene's sets name the previous positions even while nothing is skinned.
			ReservePrevious(1);
			m_Pipeline = CreatePipeline(words);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanSkinning::~VulkanSkinning()
	{
		Destroy();
	}

	void VulkanSkinning::Destroy() noexcept
	{
		m_Pipeline.reset();
		if (m_Descriptors != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_Descriptors, nullptr);
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
		if (m_SetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_Device, m_SetLayout, nullptr);
	}

	ShaderInterface VulkanSkinning::GetInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		// Byte-address buffers: runtime arrays of uint.
		for (std::uint32_t binding = 0; binding < Count; ++binding)
			result.Buffers.push_back({ 0, binding, sizeof(std::uint32_t), {} });
		result.PushConstantOffsets = { offsetof(SkinningConstants, MeshOffset), offsetof(SkinningConstants, GroupOffset),
			offsetof(SkinningConstants, GroupCount), offsetof(SkinningConstants, Padding) };
		result.LocalSize = { RAVEN_SKINNING_GROUP, 1, 1 };
		return result;
	}

	std::shared_ptr<const VulkanSkinning::Pipeline> VulkanSkinning::CreatePipeline(std::span<const std::uint32_t> words) const
	{
		auto pipeline = std::make_shared<Pipeline>();
		pipeline->Device = m_Device;
		pipeline->Handle = CreateComputePipeline(m_DeviceOwner, m_Layout, words, "vkCreateComputePipelines (skinning)");
		return pipeline;
	}

	void VulkanSkinning::PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps)
	{
		swaps.Add([this, next = CreatePipeline(words)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipeline));
			m_Pipeline = std::move(next);
			m_Refill = true;
		});
	}

	void VulkanSkinning::ReservePrevious(std::uint32_t vertices)
	{
		const auto bytes = std::max(VkDeviceSize{ vertices } * PreviousStride, VkDeviceSize{ 256 });
		if (m_Previous && m_Previous->GetSize() >= bytes)
			return;
		// Every frame fills what it reads, so a larger buffer needs no copy of the old one, which submitted frames may
		// still read (R3).
		auto larger = std::make_shared<const VulkanBuffer>(m_DeviceOwner,
			std::max(bytes, m_Previous ? m_Previous->GetSize() * 2 : 0), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			VulkanBuffer::Mapping::DeviceLocal);
		if (m_Previous)
			m_Timeline.Retire(std::move(m_Previous));
		m_Previous = std::move(larger);
	}

	VulkanSkinning::Instance* VulkanSkinning::FindInstance(ECS::Entity entity, const VulkanMeshData& mesh,
		VulkanUploadBatch& uploads)
	{
		auto& instance = m_Instances[ECS::Detail::EntityAccess::Index(entity)];
		if (instance.Range && instance.Entity == entity && instance.Mesh == mesh.Id)
			return &instance;
		// A new character, or one whose mesh was replaced: submitted frames may still draw the old range (R3).
		if (instance.Range)
			m_Timeline.Retire(std::move(instance.Range));
		instance = { entity, mesh.Id, nullptr, false, false };
		instance.Range = ReserveRange(uploads, mesh.Ranges.VertexCount);
		return instance.Range ? &instance : nullptr;
	}

	std::shared_ptr<const VulkanSkinning::Vertices> VulkanSkinning::ReserveRange(VulkanUploadBatch& uploads,
		std::uint32_t vertices)
	{
		try
		{
			return std::make_shared<const Vertices>(m_Pool, uploads, vertices);
		}
		catch (const DataError& error)
		{
			if (!std::exchange(m_ReportedFull, true))
				Log(LogLevel::Warning, std::string("Skinning: characters stay in their bind pose: ") + error.what());
			return nullptr;
		}
	}

	void VulkanSkinning::AddMesh(const VulkanMeshData& mesh, std::uint32_t target, std::uint32_t previous,
		std::uint32_t firstMatrix, std::uint32_t vertices, std::uint32_t flags)
	{
		m_Meshes.push_back({ static_cast<std::uint32_t>(mesh.Ranges.VertexOffset), target, mesh.Ranges.FirstSkin, previous,
			static_cast<std::uint32_t>(firstMatrix * sizeof(SkinMatrix)), vertices, flags,
			static_cast<std::uint32_t>(m_Groups.size()) });
		m_Groups.insert(m_Groups.end(), (vertices + RAVEN_SKINNING_GROUP - 1) / RAVEN_SKINNING_GROUP,
			static_cast<std::uint32_t>(m_Meshes.size() - 1));
	}

	void VulkanSkinning::PlanShared(RenderWorld::State& world, const MeshResolver& resolveMesh, VulkanUploadBatch& uploads)
	{
		auto& skins = world.Skins.Shared;
		for (std::size_t place = skins.size(); place < m_Shared.size(); ++place)
			if (m_Shared[place].Range)
				m_Timeline.Retire(std::move(m_Shared[place].Range));
		m_Shared.resize(skins.size());
		for (std::size_t place = 0; place < skins.size(); ++place)
		{
			auto& skin = skins[place];
			auto& shared = m_Shared[place];
			shared.Planned = false;
			if (shared.Id != skin.Id)
			{
				// Submitted frames may still draw the skin the place held (R3).
				if (shared.Range)
					m_Timeline.Retire(std::move(shared.Range));
				shared = { skin.Id, nullptr, false, false };
			}
			// Another world drawn in between may have taken the place, so this one's note that it is held no longer counts.
			skin.Filled = skin.Filled && shared.Filled;
			if (skin.Id == 0 || skin.MatrixCount == 0)
				continue;
			const auto* mesh = resolveMesh ? resolveMesh(skin.Mesh) : nullptr;
			if (!mesh || mesh->PaletteSize == 0 || mesh->PaletteSize > skin.MatrixCount || skin.VertexCount > mesh->Ranges.VertexCount)
				continue;
			if (!shared.Range && !(shared.Range = ReserveRange(uploads, skin.VertexCount)))
				continue;
			shared.Planned = true;
			AddMesh(*mesh, shared.Range->First, 0, skin.FirstMatrix, skin.VertexCount,
				RAVEN_SKINNING_FIRST | RAVEN_SKINNING_SHARED);
		}
		// Asked again next frame; until then the places draw what they hold.
		if (std::exchange(m_Refill, false))
			for (std::size_t place = 0; place < skins.size(); ++place)
				if (!m_Shared[place].Planned)
					skins[place].Filled = false;
	}

	void VulkanSkinning::Plan(RenderWorld::State* world, const MeshResolver& resolveMesh, VulkanUploadBatch& uploads)
	{
		m_Targets.clear();
		m_Meshes.clear();
		m_Groups.clear();
		// Entity indices of another world name other characters.
		if (world != m_World || (world && world->Generation != m_Generation))
		{
			for (auto& [index, instance] : m_Instances)
				m_Timeline.Retire(std::move(instance.Range));
			m_Instances.clear();
		}
		m_World = world;
		m_Generation = world ? world->Generation : 0;
		if (!world)
			return;
		for (auto& [index, instance] : m_Instances)
			instance.Planned = false;
		std::uint32_t previous = 0;
		for (const auto& skinned : world->Skins.Meshes)
		{
			auto& target = m_Targets.emplace_back();
			const auto* mesh = resolveMesh ? resolveMesh(skinned.Mesh) : nullptr;
			// The palette and the influences come from one import, so they fit unless one of them failed to reload.
			if (!mesh || mesh->PaletteSize == 0 || mesh->PaletteSize > skinned.MatrixCount)
				continue;
			auto* instance = FindInstance(skinned.Entity, *mesh, uploads);
			if (!instance)
				continue;
			instance->Planned = true;
			target = Target{ instance->Range->First, previous };
			const auto count = mesh->Ranges.VertexCount;
			AddMesh(*mesh, instance->Range->First, previous, skinned.FirstMatrix, count,
				instance->Filled ? 0u : RAVEN_SKINNING_FIRST);
			previous += count;
		}
		std::erase_if(m_Instances, [this](auto& entry)
		{
			if (entry.second.Planned)
				return false;
			m_Timeline.Retire(std::move(entry.second.Range));
			return true;
		});
		PlanShared(*world, resolveMesh, uploads);
		ReservePrevious(previous);
	}

	const VulkanSkinning::Target* VulkanSkinning::GetTarget(std::uint32_t mesh) const noexcept
	{
		return mesh < m_Targets.size() && m_Targets[mesh] ? &*m_Targets[mesh] : nullptr;
	}

	std::optional<std::uint32_t> VulkanSkinning::GetShared(std::uint32_t place) const noexcept
	{
		if (place >= m_Shared.size() || !(m_Shared[place].Filled || m_Shared[place].Planned))
			return std::nullopt;
		return m_Shared[place].Range->First;
	}

	VkDeviceSize VulkanSkinning::GetPlannedBytes() const noexcept
	{
		const auto align = VulkanUploadRing::Align;
		return m_Meshes.empty() ? 0 : align(m_World->Skins.Matrices.size() * sizeof(SkinMatrix)) +
			align(m_Meshes.size() * sizeof(MeshRecord)) + align(m_Groups.size() * sizeof(std::uint32_t));
	}

	void VulkanSkinning::Upload(std::size_t slot, VulkanUploadRing& ring)
	{
		if (m_Meshes.empty())
			return;
		const auto matrices = static_cast<std::uint32_t>(ring.Push(std::as_bytes(std::span(m_World->Skins.Matrices))));
		for (auto& mesh : m_Meshes)
			mesh.MatrixOffset += matrices;
		auto& offsets = m_RingOffsets.at(slot);
		offsets.Meshes = ring.Push(std::as_bytes(std::span(m_Meshes)));
		offsets.Groups = ring.Push(std::as_bytes(std::span(m_Groups)));
		// The slot's previous frame has completed, so its set is not in use. The pool or the ring may have been replaced
		// since it was written.
		const std::array<VkDescriptorBufferInfo, Count> buffers
		{
			VkDescriptorBufferInfo{ m_Pool.GetVertices(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Pool.GetSkins(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ ring.Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Previous->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Pool.GetSkinned(), 0, VK_WHOLE_SIZE }
		};
		std::array<VkWriteDescriptorSet, Count> writes{};
		for (std::uint32_t binding = 0; binding < Count; ++binding)
		{
			writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[binding].dstSet = m_Sets[slot];
			writes[binding].dstBinding = binding;
			writes[binding].descriptorCount = 1;
			writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[binding].pBufferInfo = &buffers[binding];
		}
		vkUpdateDescriptorSets(m_Device, Count, writes.data(), 0, nullptr);
	}

	void VulkanSkinning::Record(VkCommandBuffer commands, std::size_t slot) const
	{
		if (m_Meshes.empty())
			return;
		const auto& vk = m_DeviceOwner.GetCommands();
		constexpr VkPipelineStageFlags2KHR drawing = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT_KHR;
		// Earlier frames on this queue may still draw the ranges, and skinned what the ranges hold.
		RecordMemoryBarrier(vk, commands, drawing | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline->Handle);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, 1, &m_Sets.at(slot), 0, nullptr);
		const auto& offsets = m_RingOffsets.at(slot);
		const auto groups = static_cast<std::uint32_t>(m_Groups.size());
		const SkinningConstants constants{ static_cast<std::uint32_t>(offsets.Meshes), static_cast<std::uint32_t>(offsets.Groups),
			groups, 0 };
		vkCmdPushConstants(commands, m_Layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
		vkCmdDispatch(commands, std::min<std::uint32_t>(groups, RAVEN_SKINNING_ACROSS),
			(groups + RAVEN_SKINNING_ACROSS - 1) / RAVEN_SKINNING_ACROSS, 1);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR, drawing,
			VK_ACCESS_2_SHADER_READ_BIT_KHR);
	}

	void VulkanSkinning::Commit() noexcept
	{
		for (auto& [index, instance] : m_Instances)
			instance.Filled = instance.Filled || instance.Planned;
		if (!m_World)
			return;
		for (std::size_t place = 0; place < m_Shared.size() && place < m_World->Skins.Shared.size(); ++place)
			if (m_Shared[place].Planned && m_World->Skins.Shared[place].Id == m_Shared[place].Id)
				m_Shared[place].Filled = m_World->Skins.Shared[place].Filled = true;
	}
}
