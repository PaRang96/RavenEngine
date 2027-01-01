#include "Animation/SkinnedMeshes.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <new>

namespace Raven
{
	namespace
	{
		// Characters go to the workers in runs, a few per thread, as poses do.
		constexpr std::uint32_t RunsPerThread = 4;
		// Palette matrices one worker poses at a time, at most, unless one mesh has more: about 20 µs of work.
		constexpr std::uint32_t PieceMatrices = 1024;

		std::uint64_t HashPlacement(const Mat4& matrix) noexcept
		{
			std::uint64_t hash = 0xcbf29ce484222325ull;
			for (std::size_t row = 0; row < 3; ++row)
				for (std::size_t column = 0; column < 4; ++column)
					// Adding 0 makes -0 the same as 0.
					hash = (hash ^ std::bit_cast<std::uint32_t>(matrix(row, column) + 0.0f)) * 0x100000001b3ull;
			return hash;
		}

		// To the bit, so a transform only counts as the same when its matrix is.
		bool SameTransform(const ECS::TransformComponent& left, const ECS::TransformComponent& right) noexcept
		{
			static_assert(sizeof(ECS::TransformComponent) == 9 * sizeof(float));
			return std::memcmp(&left, &right, sizeof(left)) == 0;
		}

		// The entity's component in `pool`, or null.
		template<typename T>
		const T* Find(const ECS::Detail::PoolView& pool, ECS::Entity entity) noexcept
		{
			const auto dense = pool.Find(entity);
			return dense != ECS::Detail::PoolView::NoIndex && pool.Entities[dense] == entity ? &pool.At<const T>(dense) : nullptr;
		}

		// The simplest LOD that strays no farther than `error`.
		std::uint32_t PickLod(const ModelSkin& skin, float error) noexcept
		{
			auto lod = static_cast<std::uint32_t>(skin.Lods.size() - 1);
			while (lod > 0 && !(skin.Lods[lod].Error < error))
				--lod;
			return lod;
		}
	}

	void SkinnedMeshes::Gather(const Scene& scene, const Pools& pools, std::span<const PoseStore::Posed> characters,
		Run& run) const
	{
		for (const auto& posed : characters)
		{
			const auto* root = scene.FindNode(posed.Entity);
			if (!root)
				continue;
			run.Walk.clear();
			run.Walk.push_back(static_cast<std::uint32_t>(root - scene.m_Nodes.data()));
			while (!run.Walk.empty())
			{
				const auto& node = scene.m_Nodes[run.Walk.back()];
				run.Walk.pop_back();
				if (const auto* mesh = Find<ECS::StaticMeshComponent>(pools.Meshes, node.Entity); mesh && mesh->Mesh.IsValid())
				{
					auto& last = run.Last;
					if (!last.Lease || !(last.Asset == mesh->Mesh.Id))
					{
						last.Asset = mesh->Mesh.Id;
						last.Lease = scene.FindAsset(mesh->Mesh.Id);
					}
					if (last.Lease && last.Lease->GetSkin())
						AddMesh(scene, pools, posed, node.Entity, *last.Lease, run);
					else
						run.Carried.push_back(node.Entity);
				}
				for (auto child = node.FirstChild; child != Scene::NoNode; child = scene.m_Nodes[child].NextSibling)
				{
					const auto entity = scene.m_Nodes[child].Entity;
					// A child without a transform is not placed by this character, and another character poses its own.
					if (Find<ECS::TransformComponent>(pools.Transforms, entity) &&
						!Find<ECS::AnimatorComponent>(pools.Animators, entity))
						run.Walk.push_back(child);
				}
			}
		}
	}

	void SkinnedMeshes::AddMesh(const Scene& scene, const Pools& pools, const PoseStore::Posed& posed, ECS::Entity entity,
		const AssetLease& lease, Run& run) const
	{
		const auto& skin = lease.GetSkin();
		auto& last = run.Last;
		if (!last.Bound || last.Skeleton != posed.Skeleton->get() || last.Skin != skin.get())
		{
			last.Skeleton = posed.Skeleton->get();
			last.Skin = skin.get();
			const auto found = m_Bindings.find({ last.Skeleton, last.Skin });
			last.Bound = found == m_Bindings.end() ? nullptr : &found->second;
		}
		const auto* bound = last.Bound;
		// Written once, so the workers do not pass the line around.
		if (bound && !bound->Used.load(std::memory_order_relaxed))
			bound->Used.store(true, std::memory_order_relaxed);
		if (bound && !bound->Result)
			return;
		// Most of a character's nodes are joints without meshes, so only a mesh composes its way up to the character.
		const auto* local = entity == posed.Entity ? nullptr : Find<ECS::TransformComponent>(pools.Transforms, entity);
		// What a joint holds is placed by the joint too, which moves every frame.
		const bool direct = local && scene.FindNode(entity)->Parent == posed.Entity &&
			!Find<ECS::JointPlaceComponent>(pools.Places, entity);
		if (!direct || !last.Placed || !SameTransform(*local, last.Local))
		{
			Mat4 toModel = Mat4::Identity();
			for (auto at = entity; !(at == posed.Entity); at = scene.FindNode(at)->Parent)
			{
				toModel = Find<ECS::TransformComponent>(pools.Transforms, at)->GetMatrix() * toModel;
				if (const auto* place = Find<ECS::JointPlaceComponent>(pools.Places, at))
					toModel = place->Joint * toModel;
			}
			// One that flattens the mesh draws nothing anyway.
			Mat4 inverse;
			last.ModelToMesh = TryInverseAffine(toModel, inverse) ? std::optional(inverse) : std::nullopt;
			last.Placement = last.ModelToMesh ? HashPlacement(*last.ModelToMesh) : 0;
			last.Placed = direct;
			if (direct)
				last.Local = *local;
		}
		if (!last.ModelToMesh)
			return;
		const Job job{ entity, lease.GetMesh(), posed.Skeleton, &skin, bound, posed.Joints, *last.ModelToMesh };
		if (posed.Shared)
		{
			auto& wear = run.Wears.emplace_back(job, SharedKey{ bound ? bound->Id : 0, posed.Shared->Id, last.Placement },
				NoPlace, PickLod(*skin, posed.LodError));
			if (const auto place = m_PlaceOfKey.find(wear.Key); bound && place != m_PlaceOfKey.end())
				wear.Place = place->second;
			run.Unbound = run.Unbound || !bound;
			return;
		}
		run.Jobs.push_back(job);
		run.Matrices += static_cast<std::uint32_t>(skin->Palette.size());
		run.Unbound = run.Unbound || !bound;
	}

	const SkinnedMeshes::Binding& SkinnedMeshes::Bind(const SkeletonPointer& skeleton, const SkinPointer& skin)
	{
		auto [entry, added] = m_Bindings.try_emplace({ skeleton.get(), skin.get() }, m_NextBinding, skeleton, skin,
			std::unexpected(std::string()));
		auto& binding = entry->second;
		if (added)
		{
			++m_NextBinding;
			binding.Result = BindSkin(*skeleton, *skin);
			if (!binding.Result)
				Log(LogLevel::Warning, std::format("Animation: {}; the mesh stays in its bind pose", binding.Result.error()));
		}
		binding.Used = true;
		return binding;
	}

	void SkinnedMeshes::BindNew(Run& run)
	{
		for (auto& job : run.Jobs)
			if (!job.Bound)
				job.Bound = &Bind(*job.Skeleton, *job.Skin);
		std::erase_if(run.Jobs, [&run](const Job& job)
		{
			if (job.Bound->Result)
				return false;
			run.Matrices -= static_cast<std::uint32_t>((*job.Skin)->Palette.size());
			return true;
		});
		for (auto& wear : run.Wears)
			if (!wear.Mesh.Bound)
			{
				wear.Mesh.Bound = &Bind(*wear.Mesh.Skeleton, *wear.Mesh.Skin);
				wear.Key.Binding = wear.Mesh.Bound->Id;
			}
		std::erase_if(run.Wears, [](const Wear& wear) { return !wear.Mesh.Bound->Result; });
	}

	void SkinnedMeshes::Pose(std::span<const Job> jobs, std::uint32_t firstMesh, std::uint32_t firstMatrix, SkinFrame& frame)
		const noexcept
	{
		auto index = firstMesh;
		for (const auto& job : jobs)
		{
			auto& mesh = frame.Meshes[index];
			mesh = { job.Entity, job.Mesh, firstMatrix, static_cast<std::uint32_t>((*job.Skin)->Palette.size()) };
			const auto target = std::span(frame.Matrices).subspan(mesh.FirstMatrix, mesh.MatrixCount);
			mesh.Bounds = PoseSkin(**job.Skin, *job.Bound->Result, job.Joints, job.ModelToMesh, target);
			// Characters keep their places in the list while none comes or goes; one that moved in it counts as moved,
			// which costs a little GI work and is never wrong.
			if (index < m_PreviousMeshes.size())
			{
				const auto& before = m_PreviousMeshes[index];
				mesh.Moved = before.Entity != mesh.Entity || !(before.Mesh == mesh.Mesh) || before.MatrixCount != mesh.MatrixCount ||
					std::memcmp(&m_PreviousMatrices[before.FirstMatrix], target.data(), target.size_bytes()) != 0;
			}
			firstMatrix += mesh.MatrixCount;
			++index;
		}
	}

	void SkinnedMeshes::Share(std::span<Run> runs, SkinFrame& frame)
	{
		frame.Number = ++m_Frame;
		frame.Wearers.clear();
		// Every place first learns the nearest character that shows it, then the missing skins are posed once.
		for (auto& run : runs)
			for (auto& wear : run.Wears)
			{
				if (wear.Place == NoPlace)
				{
					// Not found by the walk, unless an earlier character of this frame has just made it.
					const auto [entry, added] = m_PlaceOfKey.try_emplace(wear.Key, NoPlace);
					if (added)
					{
						if (m_FreePlaces.empty())
						{
							entry->second = static_cast<std::uint32_t>(m_Places.size());
							m_Places.emplace_back();
						}
						else
						{
							entry->second = m_FreePlaces.back();
							m_FreePlaces.pop_back();
						}
						m_Places[entry->second] = { wear.Key, m_NextSkin++, wear.Mesh.Mesh, wear.FirstLod,
							(*wear.Mesh.Skin)->Lods[wear.FirstLod].VertexCount };
						m_SharedVertices += m_Places[entry->second].VertexCount;
					}
					wear.Place = entry->second;
				}
				auto& place = m_Places[wear.Place];
				place.LastUsed = m_Frame;
				if (wear.FirstLod < place.FirstLod)
				{
					// A nearer character needs more of the mesh: the place holds a new skin from here on.
					const auto vertices = (*wear.Mesh.Skin)->Lods[wear.FirstLod].VertexCount;
					m_SharedVertices += vertices - place.VertexCount;
					place.Id = m_NextSkin++;
					place.FirstLod = wear.FirstLod;
					place.VertexCount = vertices;
				}
				frame.Wearers.push_back({ wear.Mesh.Entity, wear.Place });
			}
		for (const auto& run : runs)
			for (const auto entity : run.Carried)
				frame.Wearers.push_back({ entity, SkinWearer::NoSkin });
		DropUnused();
		ChooseHold();
		frame.Shared.resize(m_Places.size());
		for (std::size_t index = 0; index < m_Places.size(); ++index)
		{
			const auto& place = m_Places[index];
			auto& shared = frame.Shared[index];
			const bool filled = shared.Id == place.Id && shared.Filled;
			shared = { place.Id, place.Mesh, place.FirstLod, place.VertexCount, 0, 0, place.Bounds, filled,
				filled ? std::move(shared.Pose) : std::vector<SkinMatrix>() };
		}
		for (const auto& run : runs)
			for (const auto& wear : run.Wears)
			{
				auto& shared = frame.Shared[wear.Place];
				if (shared.Filled || shared.MatrixCount != 0)
					continue;
				const auto& skin = **wear.Mesh.Skin;
				shared.FirstMatrix = static_cast<std::uint32_t>(frame.Matrices.size());
				shared.MatrixCount = static_cast<std::uint32_t>(skin.Palette.size());
				frame.Matrices.resize(frame.Matrices.size() + skin.Palette.size());
				const auto matrices = std::span(frame.Matrices).subspan(shared.FirstMatrix);
				shared.Bounds = PoseSkin(skin, *wear.Mesh.Bound->Result, wear.Mesh.Joints, wear.Mesh.ModelToMesh, matrices);
				shared.Pose.assign(matrices.begin(), matrices.end());
				m_Places[wear.Place].Bounds = shared.Bounds;
			}
	}

	void SkinnedMeshes::ChooseHold()
	{
		// At sixteen, 26 clips of a second each on eight unit types are about 800 poses, which fit at 10,000 vertices each.
		constexpr std::uint32_t MostHold = 16;
		// How long the poses must have fitted easily before they come closer together again.
		constexpr std::uint32_t CalmFrames = 120;
		std::uint32_t used = 0;
		for (const auto& place : m_Places)
			if (place.Id != 0 && place.LastUsed == m_Frame)
				used += place.VertexCount;
		m_CalmFrames = used < m_MaxShared / 3 ? m_CalmFrames + 1 : 0;
		if (used > m_MaxShared && m_Hold < MostHold)
			m_Hold *= 2;
		else if (used > m_MaxShared && !std::exchange(m_ReportedFull, true))
			Log(LogLevel::Warning, std::format("Animation: the crowd's poses in use take {} vertices, more than the {} they may; "
				"they are kept all the same", used, m_MaxShared));
		else if (m_Hold > 1 && m_CalmFrames >= CalmFrames)
		{
			// Halving it can at most double the poses in use, which still fit.
			m_Hold /= 2;
			m_CalmFrames = 0;
		}
	}

	void SkinnedMeshes::DropUnused()
	{
		if (m_SharedVertices <= m_MaxShared)
			return;
		// A character's last frame names the skin it showed then, so that one stays a little longer.
		constexpr std::uint64_t KeptFrames = 4;
		m_Unused.clear();
		for (std::uint32_t index = 0; index < m_Places.size(); ++index)
			if (m_Places[index].Id != 0 && m_Frame - m_Places[index].LastUsed > KeptFrames)
				m_Unused.push_back(index);
		std::sort(m_Unused.begin(), m_Unused.end(), [this](std::uint32_t left, std::uint32_t right)
		{
			return m_Places[left].LastUsed < m_Places[right].LastUsed;
		});
		for (const auto index : m_Unused)
		{
			if (m_SharedVertices <= m_MaxShared)
				return;
			m_SharedVertices -= m_Places[index].VertexCount;
			m_PlaceOfKey.erase(m_Places[index].Key);
			m_Places[index] = {};
			m_FreePlaces.push_back(index);
		}
	}

	void SkinnedMeshes::CutPosePieces(std::uint32_t runs)
	{
		// Runs share out characters, not their matrices: heroes a scene made one after another land in one run, and one
		// worker would pose their palettes while the others wait.
		m_PosePieces.clear();
		for (std::uint32_t index = 0; index < runs; ++index)
		{
			const auto& jobs = m_Runs[index].Jobs;
			auto [mesh, matrix] = m_Starts[index];
			PosePiece piece{ index, 0, 0, mesh, matrix };
			std::uint32_t inPiece = 0;
			for (std::uint32_t job = 0; job < jobs.size(); ++job)
			{
				const auto size = static_cast<std::uint32_t>((*jobs[job].Skin)->Palette.size());
				if (piece.JobCount > 0 && inPiece + size > PieceMatrices)
				{
					m_PosePieces.push_back(piece);
					piece = { index, job, 0, mesh, matrix };
					inPiece = 0;
				}
				++piece.JobCount;
				++mesh;
				matrix += size;
				inPiece += size;
			}
			if (piece.JobCount > 0)
				m_PosePieces.push_back(piece);
		}
	}

	void SkinnedMeshes::Update(const Scene& scene, ECS::Registry& registry, const PoseStore& poses, SkinFrame& frame,
		JobSystem* workers)
	{
		const Pools pools{ registry.GetPool(ECS::ComponentTraits<ECS::StaticMeshComponent>::Info),
			registry.GetPool(ECS::ComponentTraits<ECS::TransformComponent>::Info),
			registry.GetPool(ECS::ComponentTraits<ECS::AnimatorComponent>::Info),
			registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info) };
		std::swap(m_PreviousMeshes, frame.Meshes);
		std::swap(m_PreviousMatrices, frame.Matrices);
		for (auto& [key, binding] : m_Bindings)
			binding.Used = false;
		const auto characters = poses.GetPosed();
		const auto count = static_cast<std::uint32_t>(characters.size());
		const auto runs = std::min(count, workers ? (workers->GetWorkerCount() + 1) * RunsPerThread : 1u);
		if (m_Runs.size() < runs)
			m_Runs.resize(runs);
		const auto each = [&](const auto& body)
		{
			if (workers)
				workers->ParallelFor(runs, body);
			else
				for (std::uint32_t index = 0; index < runs; ++index)
					body(index);
		};
		// The walks only read the scene, the poses and the bindings.
		each([&](std::uint32_t index) noexcept
		{
			auto& run = m_Runs[index];
			run.Jobs.clear();
			run.Wears.clear();
			run.Carried.clear();
			// The scene's assets and the bindings may have changed since the last frame.
			run.Last = {};
			run.Matrices = 0;
			run.Unbound = run.Failed = false;
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * index / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (index + 1) / runs);
			try
			{
				Gather(scene, pools, characters.subspan(first, last - first), run);
			}
			catch (...)
			{
				// Only an allocation failure, which the calling thread reports.
				run.Failed = true;
			}
		});
		// Where each run writes; only pairs met for the first time cost more here.
		m_Starts.clear();
		std::uint32_t meshes = 0, matrices = 0;
		for (auto& run : std::span(m_Runs).first(runs))
		{
			if (run.Failed)
				throw std::bad_alloc();
			if (run.Unbound)
				BindNew(run);
			m_Starts.push_back({ meshes, matrices });
			meshes += static_cast<std::uint32_t>(run.Jobs.size());
			matrices += run.Matrices;
		}
		std::erase_if(m_Bindings, [](const auto& entry) { return !entry.second.Used; });
		frame.Meshes.resize(meshes);
		frame.Matrices.resize(matrices);
		CutPosePieces(runs);
		const auto pose = [&](std::uint32_t index) noexcept
		{
			const auto& piece = m_PosePieces[index];
			Pose(std::span(m_Runs[piece.Run].Jobs).subspan(piece.FirstJob, piece.JobCount), piece.FirstMesh, piece.FirstMatrix, frame);
		};
		if (workers && m_PosePieces.size() > 1)
			workers->ParallelFor(static_cast<std::uint32_t>(m_PosePieces.size()), pose);
		else
			for (std::uint32_t index = 0; index < m_PosePieces.size(); ++index)
				pose(index);
		Share(std::span(m_Runs).first(runs), frame);
	}
}
