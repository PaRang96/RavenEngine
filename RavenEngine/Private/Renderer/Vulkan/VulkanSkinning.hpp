#pragma once

#include "Raven/Renderer/MeshHandle.hpp"
#include "Renderer/RenderWorldState.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Raven
{
	class VulkanPipelineSwaps;
	class VulkanUploadBatch;
	class VulkanUploadRing;

	// Skins the frame's characters once, before anything draws (docs/SkeletalAnimationDesign.md, AN-B, A3): one
	// compute dispatch writes every skinned mesh's moved vertices, each into a range of the pool's skinned vertices that
	// belongs to its entity, where every pass's vertex program finds them (SkinnedVertex.hlsli). The range keeps the last
	// frame's vertices until the next frame's dispatch, which copies their positions out for the motion vectors (T6).
	// The shared skins of a crowd (docs/CrowdsDesign.md, CR3) are skinned once, when they first come, and kept until the
	// animation runtime lets them go. The context owns one; it follows whichever world it is given.
	class VulkanSkinning
	{
	public:
		using MeshResolver = std::function<const VulkanMeshData*(MeshHandle)>;
		static constexpr std::size_t FrameSlots = FramesInFlight;

		VulkanSkinning(const VulkanDevice& device, VulkanFrameTimeline& timeline, VulkanMeshPool& pool,
			std::span<const std::uint32_t> words);
		~VulkanSkinning();

		// What a reloaded program must match (docs/HotReloadDesign.md, H2).
		static ShaderInterface GetInterface();
		void PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps);

		// Plans the world's skinned meshes (RenderWorld::State::Skins), giving each entity new to them its range; the
		// pool grows through `uploads`, which must be submitted before the frame. A null world skins nothing.
		void Plan(RenderWorld::State* world, const MeshResolver& resolveMesh, VulkanUploadBatch& uploads);
		// Where the planned frame draws one skinned mesh from, by its position in SkinFrame::Meshes.
		struct Target
		{
			// The first of its skinned vertices.
			std::uint32_t First = 0;
			// The mesh's first element of the previous positions.
			std::uint32_t Previous = 0;
		};
		// Null for a mesh that is not skinned after all: it is not loaded, has no influences, or found no room.
		const Target* GetTarget(std::uint32_t mesh) const noexcept;
		// The first skinned vertex of the shared skin at a place of SkinFrame::Shared; nothing while it is not held.
		std::optional<std::uint32_t> GetShared(std::uint32_t place) const noexcept;
		VkBuffer GetVertices() const noexcept { return m_Pool.GetSkinned(); }
		// float3 per skinned vertex of the frame: where it was in the last one, in its entity's space.
		const std::shared_ptr<const VulkanBuffer>& GetPreviousPositions() const noexcept { return m_Previous; }

		VkDeviceSize GetPlannedBytes() const noexcept;
		// Writes the planned matrices and meshes into the slot's ring after its Begin. The slot's previous frame has completed.
		void Upload(std::size_t slot, VulkanUploadRing& ring);
		// Outside rendering, before any pass that draws meshes.
		void Record(VkCommandBuffer commands, std::size_t slot) const;
		// The frame was submitted: the ranges now hold its vertices.
		void Commit() noexcept;

		VulkanSkinning(const VulkanSkinning&) = delete;
		VulkanSkinning& operator=(const VulkanSkinning&) = delete;

	private:
		struct Pipeline;
		// A range of the pool's skinned vertices, returned when it is dropped.
		struct Vertices
		{
			Vertices(VulkanMeshPool& pool, VulkanUploadBatch& uploads, std::uint32_t count);
			~Vertices();
			Vertices(const Vertices&) = delete;
			Vertices& operator=(const Vertices&) = delete;

			VulkanMeshPool& Pool;
			const std::uint32_t Count;
			const std::uint32_t First;
		};
		struct Instance
		{
			ECS::Entity Entity;
			// VulkanMeshData::Id of the mesh the range was filled from.
			std::uint64_t Mesh = 0;
			std::shared_ptr<const Vertices> Range;
			// A submitted frame filled the range.
			bool Filled = false;
			// Whether the current plan skins it.
			bool Planned = false;
		};
		// What a place of SkinFrame::Shared holds.
		struct Shared
		{
			// SharedSkin::Id.
			std::uint64_t Id = 0;
			std::shared_ptr<const Vertices> Range;
			bool Filled = false;
			bool Planned = false;
		};
		// Skinning.comp.hlsl's RavenSkinnedMesh.
		struct MeshRecord
		{
			std::uint32_t Source = 0;
			std::uint32_t Target = 0;
			std::uint32_t Skin = 0;
			std::uint32_t Previous = 0;
			// The palette's byte offset: in SkinFrame::Matrices when planned, in the ring once uploaded.
			std::uint32_t MatrixOffset = 0;
			std::uint32_t VertexCount = 0;
			std::uint32_t Flags = 0;
			std::uint32_t FirstGroup = 0;
		};
		static_assert(sizeof(MeshRecord) == 32);

		std::shared_ptr<const Pipeline> CreatePipeline(std::span<const std::uint32_t> words) const;
		// The entity's range for this mesh, or null when the pool has no room.
		Instance* FindInstance(ECS::Entity entity, const VulkanMeshData& mesh, VulkanUploadBatch& uploads);
		void PlanShared(RenderWorld::State& world, const MeshResolver& resolveMesh, VulkanUploadBatch& uploads);
		void AddMesh(const VulkanMeshData& mesh, std::uint32_t target, std::uint32_t previous, std::uint32_t firstMatrix,
			std::uint32_t vertices, std::uint32_t flags);
		// A range of the pool, or null, reported once, when it has no room.
		std::shared_ptr<const Vertices> ReserveRange(VulkanUploadBatch& uploads, std::uint32_t vertices);
		void ReservePrevious(std::uint32_t vertices);
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VulkanMeshPool& m_Pool;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SetLayout = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Descriptors = VK_NULL_HANDLE;
		std::array<VkDescriptorSet, FrameSlots> m_Sets{};
		std::shared_ptr<const Pipeline> m_Pipeline;
		std::shared_ptr<const VulkanBuffer> m_Previous;

		// By entity index, for the world and generation below.
		std::unordered_map<std::uint32_t, Instance> m_Instances;
		std::vector<Shared> m_Shared;
		RenderWorld::State* m_World = nullptr;
		std::uint64_t m_Generation = 0;
		bool m_ReportedFull = false;
		// The program was reloaded, so every shared skin is skinned again as its matrices come.
		bool m_Refill = false;
		// The current frame's plan: per entry of SkinFrame::Meshes, where it draws from, or nothing; the meshes to skin;
		// and per group of the dispatch, its mesh among them.
		std::vector<std::optional<Target>> m_Targets;
		std::vector<MeshRecord> m_Meshes;
		std::vector<std::uint32_t> m_Groups;
		// Ring offsets of the slot's meshes and groups.
		struct RingOffsets
		{
			VkDeviceSize Meshes = 0;
			VkDeviceSize Groups = 0;
		};
		std::array<RingOffsets, FrameSlots> m_RingOffsets{};
	};
}
