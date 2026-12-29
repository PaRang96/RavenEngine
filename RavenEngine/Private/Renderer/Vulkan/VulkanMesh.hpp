#pragma once

#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Raven/Renderer/ColorVertex.hpp"
#include "Raven/Renderer/MeshLod.hpp"
#include "Raven/Renderer/SkinVertex.hpp"
#include "Renderer/MeshBounds.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Raven
{
	class VulkanUploadBatch;

	// Device-local vertex and index pools shared by every lit mesh (docs/RendererDesign.md, R6), and a third with the
	// joints and weights of skinned meshes' vertices (docs/SkeletalAnimationDesign.md, T4).
	// Rendering thread only. Draws bind the first two once and select a mesh by its ranges. A fourth pool holds what
	// skinning writes, a range for each skinned copy, which the vertex programs read (SkinnedVertex.hlsli).
	class VulkanMeshPool
	{
	public:
		struct Ranges
		{
			std::int32_t VertexOffset = 0;
			std::uint32_t VertexCount = 0;
			// The full mesh's indices, then its simpler LODs'.
			std::uint32_t FirstIndex = 0;
			std::uint32_t IndexCount = 0;
			// A skinned mesh's joints and weights, one per vertex; none for a static mesh.
			std::uint32_t FirstSkin = 0;
			std::uint32_t SkinCount = 0;
		};

		// maxStorageRange is the device's limit on a storage buffer binding, which the pools that skinning and the vertex
		// programs bind whole stay within.
		VulkanMeshPool(const VulkanDevice& device, VkDeviceSize maxStorageRange);

		// Copies through a staging buffer, recorded into the per-frame upload batch with no submission or
		// wait of its own (B0 contract 5; FD-22): a barrier orders the copy after earlier use of the pools,
		// the batch's closing barrier before later vertex input, and the batch keeps the staging buffer
		// and any outgrown pool buffer until the GPU has run it. A failure leaves the pools unchanged.
		Ranges Upload(VulkanUploadBatch& uploads, std::span<const ColorVertex> vertices,
			std::span<const std::uint32_t> indices, std::span<const std::uint32_t> lodIndices = {},
			std::span<const SkinVertex> skin = {});
		// Only once the GPU no longer reads the ranges, which retirement of the mesh data ensures (R3).
		void Free(const Ranges& ranges) noexcept;
		// A range of skinned vertices, whose contents a compute program writes, freed by FreeSkinned under the same rule.
		// It grows its pool like Upload.
		std::uint32_t ReserveSkinned(VulkanUploadBatch& uploads, std::uint32_t count);
		void FreeSkinned(std::uint32_t first, std::uint32_t count) noexcept;

		VkBuffer GetVertices() const noexcept { return m_Vertices.Buffer->Get(); }
		VkBuffer GetIndices() const noexcept { return m_Indices.Buffer->Get(); }
		VkBuffer GetSkins() const noexcept { return m_Skins.Buffer->Get(); }
		VkBuffer GetSkinned() const noexcept { return m_Skinned.Buffer->Get(); }

		VulkanMeshPool(const VulkanMeshPool&) = delete;
		VulkanMeshPool& operator=(const VulkanMeshPool&) = delete;

		// Elements of one pool, kept sorted by First with neighbors merged.
		struct Range
		{
			std::uint32_t First = 0;
			std::uint32_t Count = 0;
		};

		struct Pool
		{
			VkDeviceSize ElementSize = 0;
			VkBufferUsageFlags Usage = 0;
			std::uint32_t MaxElements = 0;
			std::shared_ptr<const VulkanBuffer> Buffer;
			std::uint32_t Capacity = 0;
			std::vector<Range> Free;
		};

	private:
		const VulkanDevice& m_DeviceOwner;
		Pool m_Vertices;
		Pool m_Indices;
		Pool m_Skins;
		Pool m_Skinned;
	};

	struct VulkanMeshData
	{
		VulkanMeshData(VulkanMeshPool& pool, VulkanUploadBatch& uploads,
			std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin,
			const MeshLods& lods);
		// Returns the ranges to the pool; the mesh data is retired until the GPU is done with it.
		~VulkanMeshData();

		VulkanMeshData(const VulkanMeshData&) = delete;
		VulkanMeshData& operator=(const VulkanMeshData&) = delete;

	private:
		VulkanMeshPool& m_Pool;

	public:
		// CPU triangle positions, the full mesh's, share the exact replacement/retirement lifetime of GPU data.
		std::vector<Vec3> PickVertices;
		std::vector<std::uint32_t> PickIndices;
		// A skinned mesh's influences, one per vertex, for picking it in its pose.
		std::vector<SkinVertex> PickSkin;
		MeshBounds LocalBounds;
		// How many palette entries a skinned mesh's vertices name; 0 for a static mesh.
		std::uint32_t PaletteSize = 0;
		// Unique to these contents, so what was derived from them is known to be out of date after a reload.
		std::uint64_t Id = 0;
		VulkanMeshPool::Ranges Ranges;
		// What the GPU picks from by size on screen (docs/CrowdsDesign.md, CR2): the full mesh first, then its simpler
		// LODs, all over the same vertices.
		struct Lod
		{
			// In the index pool.
			std::uint32_t FirstIndex = 0;
			std::uint32_t IndexCount = 0;
			// MeshLod::Error; 0 for the full mesh.
			float Error = 0.0f;
		};
		std::array<Lod, RAVEN_MESH_LODS> Lods{};
		std::uint32_t LodCount = 1;
	};

	class VulkanMesh
	{
	public:
		VulkanMesh(VulkanMeshPool& pool, VulkanUploadBatch& uploads,
			std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin = {},
			const MeshLods& lods = {});

		void SwapData(VulkanMesh& other) noexcept { m_Data.swap(other.m_Data); }

		const std::shared_ptr<const VulkanMeshData>& GetData() const noexcept { return m_Data; }

		VulkanMesh(const VulkanMesh&) = delete;
		VulkanMesh& operator=(const VulkanMesh&) = delete;

	private:
		std::shared_ptr<const VulkanMeshData> m_Data;
	};
}
