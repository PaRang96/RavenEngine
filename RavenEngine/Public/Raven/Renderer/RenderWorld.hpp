#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Assets/AssetRecord.hpp"
#include "Raven/Assets/AssetRef.hpp"
#include "Raven/Components/MaterialComponent.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/MeshHandle.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

namespace Raven
{
	namespace ECS
	{
		struct OutlineComponent;
	}
	class AssetLease;
	class JobSystem;
	class Scene;
	class TransformInterpolator;

	// Host-owned mirror of one scene's lit meshes and sprites for GPU-driven rendering
	// (docs/GpuDrivenDesign.md, G1; docs/RenderingContentDesign.md, B0 contract 4). Sync follows change
	// ticks and the Registry's lifecycle journal, so its cost grows with changed objects, not scene size.
	// It stores values and handles only, so it survives game-module replacement together with the Registry.
	class RenderWorld
	{
	public:
		// Leases a scene asset: a material file or a texture. Null when the reference cannot be used:
		// a material then falls back to the entity's inline values and a texture samples white
		// (FD-06). Called only for new material keys and for material files that reloaded; the world
		// keeps copies of the leases it uses (docs/RenderingContentDesign.md, B0 contract 6).
		using AssetResolver = std::function<const AssetLease*(AssetId, AssetKind)>;
		// The drawing context's pipeline key for a leased material shader (B0 contract 7); 0 draws with
		// the engine's lit pipeline. Called for new materials and when a material or its shader reloads.
		using ShaderResolver = std::function<std::uint32_t(const AssetLease&)>;
		// Maps a mesh reference to geometry of the drawing context; a null handle draws nothing.
		// Called only for new objects and changed mesh components.
		using MeshResolver = std::function<MeshHandle(ECS::Entity, AssetRef<MeshAsset>)>;

		RAVEN_API RenderWorld();
		RAVEN_API ~RenderWorld();

		// After Scene::UpdateWorldTransforms, on the rendering thread, outside view iteration.
		// A different scene, or a journal resync, rebuilds the world once. If it throws, the
		// world is cleared and the next Sync rebuilds. Sprites draw on spriteMesh, the drawing context's
		// quad (VulkanContext::GetSpriteMesh); a different one rebuilds, and a null one draws none. With
		// workers (the host's job system), objects that only moved are written on them; the result is
		// the same either way.
		RAVEN_API void Sync(Scene& scene, const AssetResolver& resolveAsset, const MeshResolver& resolveMesh,
			const ShaderResolver& resolveShader = {}, MeshHandle spriteMesh = {}, JobSystem* workers = nullptr);
		// The entities that move between fixed steps, and how far this frame is from the latest step's start to its end
		// (0 to 1), for the next Sync. They are drawn there on the GPU (docs/CrowdsDesign.md, section 18), with whatever
		// stands on them; null draws everything at its world transform. `moving` must outlive the next Sync.
		RAVEN_API void SetMotion(const TransformInterpolator* moving, float alpha) noexcept;
		// What is drawn at a joint of its parent's pose, for the next Sync: per position an entity (null for none) and
		// the joint, in the parent's model; the revision changes whenever the entities do. Such an entity is drawn at its
		// parent's place times the joint times its own transform, whatever its JointPlaceComponent says
		// (docs/CrowdsDesign.md, section 18). Both spans must outlive the next Sync.
		RAVEN_API void SetHeld(std::span<const ECS::Entity> entities, std::span<const Mat4> joints, std::uint64_t revision)
			noexcept;
		// That something below a moving entity was moved for this frame without a change tick, and is put back after it
		// the same way (Attachments::Draw and Restore): this Sync and the next check every place below the moving
		// entities instead of only those whose transforms changed.
		RAVEN_API void SetMovedUnstamped() noexcept;
		// How the entity is drawn compared with its world transform: the blended motion of the moving entity at or above
		// it, after the last Sync. Identity for an entity that does not move with one. For what the CPU places by the
		// drawn frame, such as the camera, the listener, lights and decals: drawn = delta * world.
		RAVEN_API Mat4 GetDrawnDelta(const Scene& scene, ECS::Entity entity) const noexcept;
		// Drops every object and forgets the scene; the next Sync rebuilds. The editor's marks and the input of SetMotion
		// and SetHeld stay.
		RAVEN_API void Clear() noexcept;
		// The editor's marks on the edited world (docs/EditorDesign.md, section 3.5), replacing the last ones from the
		// next Sync: the meshes of selected entities draw with `outline` in place of their own OutlineComponent, and the
		// meshes and sprites of hidden entities are not drawn. They belong to the editor alone; the scene never holds them.
		RAVEN_API void SetEditorMarks(std::span<const ECS::Entity> selected, std::span<const ECS::Entity> hidden,
			const ECS::OutlineComponent& outline);
		RAVEN_API std::size_t GetObjectCount() const noexcept;
		// Sprites in the world, drawable or not.
		RAVEN_API std::size_t GetSpriteCount() const noexcept;

		RenderWorld(const RenderWorld&) = delete;
		RenderWorld& operator=(const RenderWorld&) = delete;

		// Renderer-side state (Renderer/RenderWorldState.hpp).
		struct State;
		State& GetState() noexcept { return *m_State; }

	private:
		void SyncUnchecked(Scene& scene, const AssetResolver& resolveAsset, const MeshResolver& resolveMesh,
			const ShaderResolver& resolveShader, MeshHandle spriteMesh, JobSystem* workers);

		std::unique_ptr<State> m_State;
	};
}
