#pragma once

#include "Animation/Animators.hpp"
#include "Animation/ModelSkin.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Math/Transform.hpp"
#include "Renderer/SkinFrame.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace Raven
{
	class AssetLease;
	class JobSystem;
	class Scene;
	namespace ECS
	{
		class Registry;
	}

	// Finds the meshes the posed characters wear and poses their skins (docs/SkeletalAnimationDesign.md, A3): the
	// skinned meshes on a character's entity and below it, down to the next character (a rider on a horse is its own).
	class SkinnedMeshes
	{
	public:
		// After PoseStore::Update, before the render world syncs. Replaces `frame`, which must hold what the last
		// call wrote (the render world's own), since a mesh whose matrices did not change is not marked moved.
		// A mesh naming joints its character's skeleton lacks is left out, and so draws in its bind pose; that is
		// logged once while the pair is in use.
		RAVEN_API void Update(const Scene& scene, const ECS::Registry& registry, const PoseStore& poses,
			SkinFrame& frame, JobSystem* workers);

	private:
		struct Binding;
		using SkeletonPointer = std::shared_ptr<const ModelSkeleton>;
		using SkinPointer = std::shared_ptr<const ModelSkin>;
		// One mesh's work for the frame. The pointers are to what the scene's assets, the poses and the bindings hold.
		struct Job
		{
			ECS::Entity Entity;
			MeshHandle Mesh;
			const SkeletonPointer* Skeleton = nullptr;
			const SkinPointer* Skin = nullptr;
			// Null for a pair no binding was made for yet.
			const Binding* Bound = nullptr;
			std::span<const Mat4> Joints;
			Mat4 ModelToMesh;
		};
		struct Binding
		{
			// Kept, so that a reloaded mesh or skeleton never reuses a cached address.
			SkeletonPointer Skeleton;
			SkinPointer Skin;
			std::expected<SkinBinding, std::string> Result;
			// Set by the workers' walks.
			mutable std::atomic<bool> Used = false;
		};
		// The characters one worker walks and then poses, with lists of its own.
		struct Run
		{
			std::vector<Job> Jobs;
			std::vector<std::uint32_t> Walk;
			std::uint32_t Matrices = 0;
			// A pair without a binding is among the jobs.
			bool Unbound = false;
			// The lists could not grow.
			bool Failed = false;
		};

		// Lists the skinned meshes the characters wear.
		void Gather(const Scene& scene, const ECS::Registry& registry, std::span<const PoseStore::Posed> characters,
			Run& run) const;
		void AddMesh(const Scene& scene, const ECS::Registry& registry, const PoseStore::Posed& posed, ECS::Entity entity,
			const AssetLease& lease, Run& run) const;
		const Binding& Bind(const SkeletonPointer& skeleton, const SkinPointer& skin);
		// Binds a run's new pairs and leaves out the meshes that cannot be bound.
		void BindNew(Run& run);
		void Pose(const Run& run, std::uint32_t firstMesh, std::uint32_t firstMatrix, SkinFrame& frame) const noexcept;

		std::map<std::pair<const ModelSkeleton*, const ModelSkin*>, Binding> m_Bindings;
		// Kept between frames, so a steady scene allocates nothing (docs/CodingRules.md, rule 8).
		std::vector<Run> m_Runs;
		// Per run, its first mesh and matrix in the frame.
		std::vector<std::pair<std::uint32_t, std::uint32_t>> m_Starts;
		SkinFrame m_Previous;
	};
}
