#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Raven/Core/DataError.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Renderer/Vulkan/VulkanUploadBatch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace Raven
{
	namespace
	{
		// Initial pool sizes cover the samples and the 4,000-mesh benchmark without growth.
		constexpr std::uint32_t InitialVertices = 1u << 16;
		constexpr std::uint32_t InitialIndices = 1u << 18;
		constexpr std::uint32_t InitialSkins = 1u << 14;
		constexpr std::uint32_t InitialSkinned = 1u << 14;

		void CheckIndices(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices)
		{
			for (const auto index : indices)
				if (index >= vertices.size())
					throw std::invalid_argument("Mesh index is outside the vertex array");
		}

		std::span<const ColorVertex> ValidateMesh(std::span<const ColorVertex> vertices,
			std::span<const std::uint32_t> indices)
		{
			if (vertices.empty() || indices.empty() || indices.size() % 3 != 0 ||
				indices.size() > std::numeric_limits<std::uint32_t>::max() ||
				vertices.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
				throw std::invalid_argument("A mesh requires vertices and complete indexed triangles");
			for (const auto& vertex : vertices)
			{
				const float normalLength = std::hypot(vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]);
				if (!std::isfinite(normalLength) || normalLength == 0.0f ||
					!std::isfinite(vertex.UV[0]) || !std::isfinite(vertex.UV[1]))
					throw std::invalid_argument("Mesh vertices need finite UVs and nonzero finite normals");
			}
			CheckIndices(vertices, indices);
			return vertices;
		}

		void CheckLods(std::span<const ColorVertex> vertices, const MeshLods& lods)
		{
			if (lods.Entries.size() >= RAVEN_MESH_LODS)
				throw std::invalid_argument("A mesh has too many simpler LODs");
			for (const auto& lod : lods.Entries)
				if (lod.IndexCount == 0 || lod.IndexCount % 3 != 0 || lod.FirstIndex > lods.Indices.size() ||
					lod.IndexCount > lods.Indices.size() - lod.FirstIndex || !std::isfinite(lod.Error))
					throw std::invalid_argument("A mesh LOD requires complete triangles among the LOD indices");
			CheckIndices(vertices, lods.Indices);
		}

		std::vector<Vec3> PickPositions(std::span<const ColorVertex> vertices)
		{
			std::vector<Vec3> positions;
			positions.reserve(vertices.size());
			for (const auto& vertex : vertices)
				positions.push_back({ vertex.Position[0], vertex.Position[1], vertex.Position[2] });
			return positions;
		}

		std::shared_ptr<const VulkanBuffer> CreatePoolBuffer(const VulkanDevice& device,
			const VulkanMeshPool::Pool& pool, std::uint32_t capacity)
		{
			return std::make_shared<const VulkanBuffer>(device, pool.ElementSize * capacity,
				pool.Usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VulkanBuffer::Mapping::DeviceLocal);
		}

		VulkanMeshPool::Pool CreatePool(const VulkanDevice& device, VkDeviceSize elementSize, VkBufferUsageFlags usage, std::uint32_t maxElements, std::uint32_t capacity)
		{
			VulkanMeshPool::Pool pool{ elementSize, usage, maxElements };
			pool.Buffer = CreatePoolBuffer(device, pool, capacity);
			pool.Capacity = capacity;
			pool.Free.push_back({ 0, capacity });
			return pool;
		}

		std::optional<std::uint32_t> TakeFirstFit(VulkanMeshPool::Pool& pool, std::uint32_t count)
		{
			for (auto range = pool.Free.begin(); range != pool.Free.end(); ++range)
			{
				if (range->Count < count)
					continue;
				const auto first = range->First;
				range->First += count;
				range->Count -= count;
				if (range->Count == 0)
					pool.Free.erase(range);
				return first;
			}
			return std::nullopt;
		}

		void GiveBack(VulkanMeshPool::Pool& pool, VulkanMeshPool::Range freed)
		{
			auto next = std::lower_bound(pool.Free.begin(), pool.Free.end(), freed.First,
				[](const auto& range, std::uint32_t first) { return range.First < first; });
			if (next != pool.Free.begin())
			{
				auto previous = std::prev(next);
				if (previous->First + previous->Count == freed.First)
				{
					previous->Count += freed.Count;
					if (next != pool.Free.end() && previous->First + previous->Count == next->First)
					{
						previous->Count += next->Count;
						pool.Free.erase(next);
					}
					return;
				}
			}
			if (next != pool.Free.end() && freed.First + freed.Count == next->First)
			{
				next->First = freed.First;
				next->Count += freed.Count;
				return;
			}
			pool.Free.insert(next, freed);
		}

		// A pool buffer a larger one replaced, whose contents are still to be copied.
		struct Outgrown
		{
			std::shared_ptr<const VulkanBuffer> Buffer;
			std::uint32_t Capacity = 0;
		};

		// Allocates first fit, growing the pool when no range fits. A grown pool keeps the old buffer
		// in outgrown so the caller can copy its contents and retire it.
		std::uint32_t Allocate(const VulkanDevice& device, VulkanMeshPool::Pool& pool, std::uint32_t count,
			Outgrown& outgrown)
		{
			if (const auto first = TakeFirstFit(pool, count))
				return *first;
			if (count > pool.MaxElements - pool.Capacity)
				// Content can exceed it, so it is a data error: the mesh draws nothing (FD-06).
				throw DataError("Mesh pool cannot grow to fit the mesh");
			const auto capacity = static_cast<std::uint32_t>(std::min<std::uint64_t>(pool.MaxElements,
				std::max<std::uint64_t>(std::uint64_t{ pool.Capacity } * 2, std::uint64_t{ pool.Capacity } + count)));
			auto buffer = CreatePoolBuffer(device, pool, capacity);
			outgrown = { std::exchange(pool.Buffer, std::move(buffer)), pool.Capacity };
			GiveBack(pool, { pool.Capacity, capacity - pool.Capacity });
			pool.Capacity = capacity;
			const auto first = TakeFirstFit(pool, count);
			if (!first)
				throw std::logic_error("Grown mesh pool has no fitting range");
			return *first;
		}

		void TryGiveBack(VulkanMeshPool::Pool& pool, VulkanMeshPool::Range freed) noexcept
		{
			try
			{
				GiveBack(pool, freed);
			}
			catch (...)
			{
				// Only a failed free-list insertion gets here; the range stays unused until shutdown.
			}
		}

		void KeepOutgrown(VulkanUploadBatch& uploads, std::span<const Outgrown> outgrown)
		{
			for (const auto& old : outgrown)
				if (old.Buffer)
					uploads.Keep(old.Buffer);
		}

		// Orders the batch's copies after earlier use of the pools, then copies each outgrown buffer into its pool.
		void RecordGrowth(const VulkanDeviceCommands& vk, VkCommandBuffer commands, std::span<const VulkanMeshPool::Pool> pools,
			std::span<const Outgrown> outgrown)
		{
			// Earlier uploads and frames may still write or read the pools, including freed ranges; skinning reads the
			// vertices and writes the skinned ones.
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR |
				VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT_KHR | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT_KHR,
				VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
			bool grown = false;
			for (std::size_t pool = 0; pool < pools.size(); ++pool)
			{
				if (!outgrown[pool].Buffer)
					continue;
				grown = true;
				const VkBufferCopy region{ 0, 0, pools[pool].ElementSize * outgrown[pool].Capacity };
				vkCmdCopyBuffer(commands, outgrown[pool].Buffer->Get(), pools[pool].Buffer->Get(), 1, &region);
			}
			// A grown pool's copied free space may overlap the new ranges.
			if (grown)
				RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
					VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		}

		// Later uploads in the same batch may reuse or grow the pools; the batch's closing barrier makes the copies
		// visible to vertex input and skinning.
		void RecordCopied(const VulkanDeviceCommands& vk, VkCommandBuffer commands)
		{
			RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR,
				VK_PIPELINE_STAGE_2_COPY_BIT_KHR, VK_ACCESS_2_TRANSFER_READ_BIT_KHR | VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR);
		}

		// How many palette entries the influences name. Every vertex has some, and one for each.
		std::uint32_t CountPalette(std::span<const ColorVertex> vertices, std::span<const SkinVertex> skin)
		{
			if (skin.empty())
				return 0;
			if (skin.size() != vertices.size())
				throw std::invalid_argument("A skinned mesh needs joints and weights for every vertex");
			std::uint32_t entries = 0;
			for (const auto& vertex : skin)
				for (std::size_t slot = 0; slot < vertex.Joints.size(); ++slot)
					if (vertex.Weights[slot] != 0)
						entries = std::max(entries, vertex.Joints[slot] + 1u);
			return entries;
		}

		// Rendering thread only, like the pool.
		std::uint64_t NextMeshId() noexcept
		{
			static std::uint64_t next = 0;
			return ++next;
		}
	}

	VulkanMeshPool::VulkanMeshPool(const VulkanDevice& device, VkDeviceSize maxStorageRange)
		: m_DeviceOwner(device)
	{
		const auto within = [maxStorageRange](VkDeviceSize elementSize, std::uint32_t most)
		{
			return static_cast<std::uint32_t>(std::min<VkDeviceSize>(most, maxStorageRange / elementSize));
		};
		// vkCmdDrawIndexed takes a signed vertex offset.
		m_Vertices = CreatePool(device, sizeof(ColorVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			within(sizeof(ColorVertex), static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())), InitialVertices);
		m_Indices = CreatePool(device, sizeof(std::uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
			std::numeric_limits<std::uint32_t>::max(), InitialIndices);
		m_Skins = CreatePool(device, sizeof(SkinVertex), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			within(sizeof(SkinVertex), std::numeric_limits<std::uint32_t>::max()), InitialSkins);
		// A mesh entry names a skinned vertex in 31 bits.
		m_Skinned = CreatePool(device, RAVEN_SKINNED_STRIDE, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
			within(RAVEN_SKINNED_STRIDE, static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())), InitialSkinned);
	}

	VulkanMeshPool::Ranges VulkanMeshPool::Upload(VulkanUploadBatch& uploads, std::span<const ColorVertex> vertices,
		std::span<const std::uint32_t> indices, std::span<const std::uint32_t> lodIndices, std::span<const SkinVertex> skin)
	{
		// What each pool receives: its data in one or two runs, one after another.
		const std::array<std::array<std::span<const std::byte>, 2>, 3> parts{ {
			{ std::as_bytes(vertices), {} }, { std::as_bytes(indices), std::as_bytes(lodIndices) }, { std::as_bytes(skin), {} } } };
		const auto bytesOf = [&parts](std::size_t part) { return parts[part][0].size() + parts[part][1].size(); };
		// Everything that can fail before submission runs before the pools change, or on copies.
		VkDeviceSize stagingBytes = 0;
		for (std::size_t part = 0; part < parts.size(); ++part)
			stagingBytes += bytesOf(part);
		auto staging = std::make_shared<const VulkanBuffer>(m_DeviceOwner, stagingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VulkanBuffer::Mapping::Persistent);
		std::array<Pool, 3> pools{ m_Vertices, m_Indices, m_Skins };
		std::array<Outgrown, 3> outgrown;
		const std::array counts{ static_cast<std::uint32_t>(vertices.size()),
			static_cast<std::uint32_t>(indices.size() + lodIndices.size()),
			static_cast<std::uint32_t>(skin.size()) };
		std::array<std::uint32_t, 3> first{};
		VkDeviceSize written = 0;
		for (std::size_t part = 0; part < parts.size(); ++part)
		{
			if (counts[part] == 0)
				continue;
			for (const auto run : parts[part])
			{
				if (!run.empty())
					std::memcpy(staging->GetMapped() + written, run.data(), run.size());
				written += run.size();
			}
			first[part] = Allocate(m_DeviceOwner, pools[part], counts[part], outgrown[part]);
		}

		// The keep list grows before anything is recorded, so recording cannot fail halfway.
		uploads.Keep(staging);
		KeepOutgrown(uploads, outgrown);
		const auto commands = uploads.Record();
		RecordGrowth(m_DeviceOwner.GetCommands(), commands, pools, outgrown);
		VkDeviceSize read = 0;
		for (std::size_t part = 0; part < parts.size(); ++part)
		{
			if (counts[part] == 0)
				continue;
			const VkBufferCopy region{ read, pools[part].ElementSize * first[part], bytesOf(part) };
			vkCmdCopyBuffer(commands, staging->Get(), pools[part].Buffer->Get(), 1, &region);
			read += bytesOf(part);
		}
		RecordCopied(m_DeviceOwner.GetCommands(), commands);

		// Committed: nothing below throws.
		m_Vertices = std::move(pools[0]);
		m_Indices = std::move(pools[1]);
		m_Skins = std::move(pools[2]);
		return { static_cast<std::int32_t>(first[0]), counts[0], first[1], counts[1], first[2], counts[2] };
	}

	std::uint32_t VulkanMeshPool::ReserveSkinned(VulkanUploadBatch& uploads, std::uint32_t count)
	{
		std::array<Pool, 1> pools{ m_Skinned };
		std::array<Outgrown, 1> outgrown;
		const auto first = Allocate(m_DeviceOwner, pools[0], count, outgrown[0]);
		if (outgrown[0].Buffer)
		{
			KeepOutgrown(uploads, outgrown);
			const auto commands = uploads.Record();
			RecordGrowth(m_DeviceOwner.GetCommands(), commands, pools, outgrown);
			RecordCopied(m_DeviceOwner.GetCommands(), commands);
		}
		m_Skinned = std::move(pools[0]);
		return first;
	}

	void VulkanMeshPool::FreeSkinned(std::uint32_t first, std::uint32_t count) noexcept
	{
		TryGiveBack(m_Skinned, { first, count });
	}

	void VulkanMeshPool::Free(const Ranges& ranges) noexcept
	{
		TryGiveBack(m_Vertices, { static_cast<std::uint32_t>(ranges.VertexOffset), ranges.VertexCount });
		TryGiveBack(m_Indices, { ranges.FirstIndex, ranges.IndexCount });
		if (ranges.SkinCount != 0)
			TryGiveBack(m_Skins, { ranges.FirstSkin, ranges.SkinCount });
	}

	VulkanMeshData::VulkanMeshData(VulkanMeshPool& pool, VulkanUploadBatch& uploads,
		std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin,
		const MeshLods& lods)
		: m_Pool(pool),
		  PickVertices(PickPositions(ValidateMesh(vertices, indices))),
		  PickIndices(indices.begin(), indices.end()),
		  PickSkin(skin.begin(), skin.end()),
		  LocalBounds(CalculateMeshBounds(vertices, indices)),
		  PaletteSize(CountPalette(vertices, skin)),
		  Id(NextMeshId()),
		  Ranges((CheckLods(vertices, lods), pool.Upload(uploads, vertices, indices, lods.Indices, skin)))
	{
		const auto full = static_cast<std::uint32_t>(indices.size());
		Lods[0] = { Ranges.FirstIndex, full, 0.0f };
		for (const auto& lod : lods.Entries)
			Lods[LodCount++] = { Ranges.FirstIndex + full + lod.FirstIndex, lod.IndexCount, lod.Error };
	}

	VulkanMeshData::~VulkanMeshData()
	{
		m_Pool.Free(Ranges);
	}

	VulkanMesh::VulkanMesh(VulkanMeshPool& pool, VulkanUploadBatch& uploads,
		std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices, std::span<const SkinVertex> skin,
		const MeshLods& lods)
		: m_Data(std::make_shared<const VulkanMeshData>(pool, uploads, vertices, indices, skin, lods))
	{
	}
}
