#include "Animation/SkinnedMeshes.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <new>
#include <optional>

namespace Raven
{
	namespace
	{
		// Characters go to the workers in runs, a few per thread, as poses do.
		constexpr std::uint32_t RunsPerThread = 4;

		// The inverse of an affine transform, or nothing for one that flattens a mesh, which draws nothing anyway.
		std::optional<Mat4> TryInverseAffine(const Mat4& matrix) noexcept
		{
			Mat4 inverseTranspose;
			if (!TryNormalMatrix(matrix, inverseTranspose))
				return std::nullopt;
			Mat4 result = Mat4::Identity();
			for (std::size_t row = 0; row < 3; ++row)
			{
				float moved = 0.0f;
				for (std::size_t column = 0; column < 3; ++column)
				{
					result(row, column) = inverseTranspose(column, row);
					moved += result(row, column) * matrix(column, 3);
				}
				result(row, 3) = -moved;
			}
			return result;
		}
	}

	void SkinnedMeshes::Gather(const Scene& scene, const ECS::Registry& registry, std::span<const PoseStore::Posed> characters,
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
				if (const auto* mesh = registry.TryGet<ECS::StaticMeshComponent>(node.Entity); mesh && mesh->Mesh.IsValid())
				{
					const auto* lease = scene.FindAsset(mesh->Mesh.Id);
					if (lease && lease->GetSkin())
						AddMesh(scene, registry, posed, node.Entity, *lease, run);
				}
				for (auto child = node.FirstChild; child != Scene::NoNode; child = scene.m_Nodes[child].NextSibling)
				{
					const auto entity = scene.m_Nodes[child].Entity;
					// A child without a transform is not placed by this character, and another character poses its own.
					if (registry.TryGet<ECS::TransformComponent>(entity) &&
						!registry.TryGet<ECS::AnimatorComponent>(entity))
						run.Walk.push_back(child);
				}
			}
		}
	}

	void SkinnedMeshes::AddMesh(const Scene& scene, const ECS::Registry& registry, const PoseStore::Posed& posed, ECS::Entity entity,
		const AssetLease& lease, Run& run) const
	{
		const auto& skin = lease.GetSkin();
		const auto found = m_Bindings.find({ posed.Skeleton.get(), skin.get() });
		const auto* bound = found == m_Bindings.end() ? nullptr : &found->second;
		// Written once, so the workers do not pass the line around.
		if (bound && !bound->Used.load(std::memory_order_relaxed))
			bound->Used.store(true, std::memory_order_relaxed);
		if (bound && !bound->Result)
			return;
		// Most of a character's nodes are joints without meshes, so only a mesh composes its way up to the character.
		Mat4 toModel = Mat4::Identity();
		for (auto at = entity; !(at == posed.Entity); at = scene.FindNode(at)->Parent)
			toModel = registry.TryGet<ECS::TransformComponent>(at)->GetMatrix() * toModel;
		const auto modelToMesh = TryInverseAffine(toModel);
		if (!modelToMesh)
			return;
		run.Jobs.push_back({ entity, lease.GetMesh(), &posed.Skeleton, &skin, bound, posed.Joints, *modelToMesh });
		run.Matrices += static_cast<std::uint32_t>(skin->Palette.size());
		run.Unbound = run.Unbound || !bound;
	}

	const SkinnedMeshes::Binding& SkinnedMeshes::Bind(const SkeletonPointer& skeleton, const SkinPointer& skin)
	{
		auto [entry, added] = m_Bindings.try_emplace({ skeleton.get(), skin.get() }, skeleton, skin,
			std::unexpected(std::string()));
		auto& binding = entry->second;
		if (added)
		{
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
	}

	void SkinnedMeshes::Pose(const Run& run, std::uint32_t firstMesh, std::uint32_t firstMatrix, SkinFrame& frame) const noexcept
	{
		auto index = firstMesh;
		for (const auto& job : run.Jobs)
		{
			auto& mesh = frame.Meshes[index];
			mesh = { job.Entity, job.Mesh, firstMatrix, static_cast<std::uint32_t>((*job.Skin)->Palette.size()) };
			const auto target = std::span(frame.Matrices).subspan(mesh.FirstMatrix, mesh.MatrixCount);
			mesh.Bounds = PoseSkin(**job.Skin, *job.Bound->Result, job.Joints, job.ModelToMesh, target);
			// Characters keep their places in the list while none comes or goes; one that moved in it counts as moved,
			// which costs a little GI work and is never wrong.
			if (index < m_Previous.Meshes.size())
			{
				const auto& before = m_Previous.Meshes[index];
				mesh.Moved = before.Entity != mesh.Entity || !(before.Mesh == mesh.Mesh) || before.MatrixCount != mesh.MatrixCount ||
					std::memcmp(&m_Previous.Matrices[before.FirstMatrix], target.data(), target.size_bytes()) != 0;
			}
			firstMatrix += mesh.MatrixCount;
			++index;
		}
	}

	void SkinnedMeshes::Update(const Scene& scene, const ECS::Registry& registry, const PoseStore& poses, SkinFrame& frame,
		JobSystem* workers)
	{
		std::swap(m_Previous, frame);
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
			run.Matrices = 0;
			run.Unbound = run.Failed = false;
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * index / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (index + 1) / runs);
			try
			{
				Gather(scene, registry, characters.subspan(first, last - first), run);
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
		each([&](std::uint32_t index) noexcept
		{
			Pose(m_Runs[index], m_Starts[index].first, m_Starts[index].second, frame);
		});
	}
}
