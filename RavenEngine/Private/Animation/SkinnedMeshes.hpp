#pragma once

#include "Animation/Animators.hpp"
#include "Animation/ModelSkin.hpp"
#include "Raven/Assets/AssetId.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Math/Transform.hpp"
#include "Renderer/SkinFrame.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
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
	// The meshes of a crowd show shared skins (docs/CrowdsDesign.md, CR3), which this class keeps: one per mesh and
	// crowd pose, skinned down to the simplest LOD that its nearest character still needs.
	class SkinnedMeshes
	{
	public:
		// The vertices of the shared skins kept at once, 160 MB of them. Beyond it, those unused longest go. While the ones
		// in use alone pass it, GetHold grows.
		static constexpr std::uint32_t DefaultMaxShared = 8'000'000;

		explicit SkinnedMeshes(std::uint32_t maxSharedVertices = DefaultMaxShared) noexcept : m_MaxShared(maxSharedVertices) {}

		// After PoseStore::Update, before the render world syncs. Replaces `frame`, which must hold what the last
		// call wrote (the render world's own), since a mesh whose matrices did not change is not marked moved.
		// A mesh naming joints its character's skeleton lacks is left out, and so draws in its bind pose; that is
		// logged once while the pair is in use.
		RAVEN_API void Update(const Scene& scene, ECS::Registry& registry, const PoseStore& poses,
			SkinFrame& frame, JobSystem* workers);

		// PoseTiers::Hold for the next frame. A crowd whose poses do not fit moves in larger steps, so fewer poses are in
		// use at once, instead of losing any.
		std::uint32_t GetHold() const noexcept { return m_Hold; }
		std::uint64_t GetSharedVertices() const noexcept { return m_SharedVertices; }

	private:
		struct Binding;
		using SkeletonPointer = std::shared_ptr<const ModelSkeleton>;
		using SkinPointer = std::shared_ptr<const ModelSkin>;
		static constexpr std::uint32_t NoPlace = 0xffffffffu;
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
		// What a shared skin shows: a mesh on a skeleton (Binding::Id), a crowd pose, and how the mesh sits on its
		// character, hashed, which is the same for every copy of one model.
		struct SharedKey
		{
			std::uint64_t Binding = 0;
			std::uint64_t Pose = 0;
			std::uint64_t Placement = 0;

			bool operator==(const SharedKey&) const = default;
		};
		struct SharedKeyHash
		{
			std::size_t operator()(const SharedKey& key) const noexcept
			{
				return static_cast<std::size_t>((key.Pose * 0x9e3779b97f4a7c15ull ^ key.Binding) * 0xff51afd7ed558ccdull ^
					key.Placement);
			}
		};
		// A mesh that shows a shared skin this frame.
		struct Wear
		{
			Job Mesh;
			SharedKey Key;
			std::uint32_t Place = NoPlace;
			std::uint32_t FirstLod = 0;
		};
		// A kept shared skin, at its place in SkinFrame::Shared.
		struct Place
		{
			SharedKey Key;
			// SharedSkin's; Id is 0 while the place is empty.
			std::uint64_t Id = 0;
			MeshHandle Mesh;
			std::uint32_t FirstLod = 0;
			std::uint32_t VertexCount = 0;
			MeshBounds Bounds{};
			std::uint64_t LastUsed = 0;
		};
		struct Binding
		{
			std::uint64_t Id = 0;
			// Kept, so that a reloaded mesh or skeleton never reuses a cached address.
			SkeletonPointer Skeleton;
			SkinPointer Skin;
			std::expected<SkinBinding, std::string> Result;
			// Set by the workers' walks.
			mutable std::atomic<bool> Used = false;
		};
		// The last mesh a worker looked up. A crowd's neighbours wear the same model, so most lookups end here.
		struct Recent
		{
			AssetId Asset;
			const AssetLease* Lease = nullptr;
			const ModelSkeleton* Skeleton = nullptr;
			const ModelSkin* Skin = nullptr;
			const Binding* Bound = nullptr;
			// The transform of a mesh right below its character, and what follows from it.
			ECS::TransformComponent Local;
			bool Placed = false;
			std::optional<Mat4> ModelToMesh;
			std::uint64_t Placement = 0;
		};
		// The characters one worker walks and then poses, with lists of its own.
		struct Run
		{
			std::vector<Job> Jobs;
			std::vector<Wear> Wears;
			// The characters' meshes without a skin.
			std::vector<ECS::Entity> Carried;
			std::vector<std::uint32_t> Walk;
			Recent Last;
			std::uint32_t Matrices = 0;
			// A pair without a binding is among the jobs.
			bool Unbound = false;
			// The lists could not grow.
			bool Failed = false;
		};

		// The pools a frame's walks read, looked up once: a walk meets every node below every character.
		struct Pools
		{
			ECS::Detail::PoolView Meshes;
			ECS::Detail::PoolView Transforms;
			ECS::Detail::PoolView Animators;
			ECS::Detail::PoolView Places;
		};
		// Lists the skinned meshes the characters wear.
		void Gather(const Scene& scene, const Pools& pools, std::span<const PoseStore::Posed> characters, Run& run) const;
		void AddMesh(const Scene& scene, const Pools& pools, const PoseStore::Posed& posed, ECS::Entity entity,
			const AssetLease& lease, Run& run) const;
		const Binding& Bind(const SkeletonPointer& skeleton, const SkinPointer& skin);
		// Binds a run's new pairs and leaves out the meshes that cannot be bound.
		void BindNew(Run& run);
		void Pose(std::span<const Job> jobs, std::uint32_t firstMesh, std::uint32_t firstMatrix, SkinFrame& frame) const noexcept;
		// Cuts the runs' meshes into pieces of about PieceMatrices palette matrices each, for Pose.
		void CutPosePieces(std::uint32_t runs);
		// The frame's shared skins: places for new ones, matrices for those the renderer does not hold yet, and who
		// shows them. Matrices go after the frame's own.
		void Share(std::span<Run> runs, SkinFrame& frame);
		void DropUnused();
		// Lets the crowd's poses move in larger steps while those in use pass the limit.
		void ChooseHold();

		std::map<std::pair<const ModelSkeleton*, const ModelSkin*>, Binding> m_Bindings;
		// Kept between frames, so a steady scene allocates nothing (docs/CodingRules.md, rule 8).
		std::vector<Run> m_Runs;
		// Per run, its first mesh and matrix in the frame.
		std::vector<std::pair<std::uint32_t, std::uint32_t>> m_Starts;
		// A run's meshes one worker poses, and where the first of them goes in the frame.
		struct PosePiece
		{
			std::uint32_t Run = 0;
			std::uint32_t FirstJob = 0;
			std::uint32_t JobCount = 0;
			std::uint32_t FirstMesh = 0;
			std::uint32_t FirstMatrix = 0;
		};
		std::vector<PosePiece> m_PosePieces;
		std::vector<SkinnedMesh> m_PreviousMeshes;
		std::vector<SkinMatrix> m_PreviousMatrices;
		std::vector<Place> m_Places;
		std::vector<std::uint32_t> m_FreePlaces;
		std::unordered_map<SharedKey, std::uint32_t, SharedKeyHash> m_PlaceOfKey;
		std::vector<std::uint32_t> m_Unused;
		std::uint64_t m_SharedVertices = 0;
		std::uint32_t m_MaxShared = DefaultMaxShared;
		std::uint32_t m_Hold = 1;
		// Frames in a row whose poses fitted easily.
		std::uint32_t m_CalmFrames = 0;
		bool m_ReportedFull = false;
		std::uint64_t m_Frame = 0;
		std::uint64_t m_NextBinding = 1;
		std::uint64_t m_NextSkin = 1;
	};
}
