#include "Renderer/RenderWorldState.hpp"

#include "Core/JobSystem.hpp"
#include "Renderer/DrawChecks.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Components/OutlineComponent.hpp"
#include "Raven/Components/SpriteComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Renderer/Vulkan/VulkanTexture.hpp"
#include "Scene/TransformInterpolator.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <new>
#include <span>

namespace Raven
{
	namespace
	{
		using ECS::Entity;
		using Pool = ECS::Detail::PoolView;

		std::uint32_t IndexOf(Entity entity) noexcept
		{
			return ECS::Detail::EntityAccess::Index(entity);
		}

		// Records compared byte for byte: a written one is the same only if every word is.
		template<typename Record>
		bool SameRecord(const Record& left, const Record& right) noexcept
		{
			return std::memcmp(&left, &right, sizeof(Record)) == 0;
		}

		std::array<Vec4, 3> RowsOf(const Mat4& matrix) noexcept
		{
			std::array<Vec4, 3> rows;
			for (std::size_t row = 0; row < 3; ++row)
				rows[row] = { matrix(row, 0), matrix(row, 1), matrix(row, 2), matrix(row, 3) };
			return rows;
		}

		Mat4 MatrixOf(const std::array<Vec4, 3>& rows) noexcept
		{
			Mat4 matrix = Mat4::Identity();
			for (std::size_t row = 0; row < 3; ++row)
			{
				matrix(row, 0) = rows[row].X;
				matrix(row, 1) = rows[row].Y;
				matrix(row, 2) = rows[row].Z;
				matrix(row, 3) = rows[row].W;
			}
			return matrix;
		}

		// A sprite's unit quad (X across, Z up) placed by its size and pivot, relative to its entity.
		Mat4 SpriteLocal(const ECS::SpriteComponent& sprite) noexcept
		{
			const auto& place = sprite.SizePivot;
			return Translation({ (0.5f - place.Z) * place.X, 0.0f, (0.5f - place.W) * place.Y }) * Scale({ place.X, 1.0f, place.Y });
		}

		// Unique across every render world in the process, so a renderer that compares the world's
		// address and generation never mistakes a new world at a reused address for one it uploaded.
		std::uint64_t NextGeneration() noexcept
		{
			static std::atomic<std::uint64_t> next{ 0 };
			return next.fetch_add(1, std::memory_order_relaxed) + 1;
		}

		// An outline's record word (RAVEN_OUTLINE_* in Shaders/Raven/Limits.hlsli): the color as sRGB bytes, the width
		// rounded to whole pixels from 1 to the most, and whether it shows through what stands in front.
		std::uint32_t PackOutline(const ECS::OutlineComponent& outline) noexcept
		{
			const auto byte = [](float value)
			{
				return static_cast<std::uint32_t>(std::lround((std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f) * 255.0f));
			};
			const float width = std::isfinite(outline.WidthPixels) ? outline.WidthPixels : 1.0f;
			const auto pixels = static_cast<std::uint32_t>(std::clamp(std::lround(width), 1l, long{ RAVEN_OUTLINE_MAX_WIDTH }));
			return byte(outline.Color.X) | byte(outline.Color.Y) << 8 | byte(outline.Color.Z) << 16 |
				(pixels - 1) << RAVEN_OUTLINE_WIDTH_SHIFT | RAVEN_OUTLINE_PRESENT |
				(outline.Visibility == ECS::OutlineVisibility::Always ? std::uint32_t{ RAVEN_OUTLINE_ALWAYS } : 0u);
		}
	}

	// Reads registry and scene internals as Scene does; every borrowed pool view is used only
	// within one Sync, which makes no structural change.
	class RenderWorldSync
	{
	public:
		RenderWorldSync(RenderWorld::State& state, const Scene& scene, ECS::Registry& registry,
			const RenderWorld::AssetResolver& resolveAsset, const RenderWorld::MeshResolver& resolveMesh,
			const RenderWorld::ShaderResolver& resolveShader)
			: m_State(state), m_Scene(scene), m_Registry(registry), m_Resolve(resolveAsset), m_ResolveShader(resolveShader),
			  m_ResolveMesh(resolveMesh),
			  m_Meshes(registry.GetPool(ECS::ComponentTraits<ECS::StaticMeshComponent>::Info)),
			  m_Worlds(registry.GetPool(ECS::ComponentTraits<ECS::WorldTransformComponent>::Info)),
			  m_Materials(registry.GetPool(ECS::ComponentTraits<ECS::MaterialComponent>::Info)),
			  m_Sprites(registry.GetPool(ECS::ComponentTraits<ECS::SpriteComponent>::Info)),
			  m_Outlines(registry.GetPool(ECS::ComponentTraits<ECS::OutlineComponent>::Info)),
			  m_Transforms(registry.GetPool(ECS::ComponentTraits<ECS::TransformComponent>::Info)),
			  m_Places(registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info)),
			  m_Owners(registry.GetIterationState().Owners)
		{
		}

		void Rebuild()
		{
			auto& state = m_State;
			state.Generation = NextGeneration();
			state.Objects.clear();
			state.Entities.clear();
			state.Sources.clear();
			state.Placements.clear();
			state.DirtyPlacements.clear();
			state.PlacementDirtyFlags.clear();
			state.RootsStale = true;
			// A new scene's moving and held entities are found again.
			state.MembersSeen = ~0ull;
			state.HeldSeen = ~0ull;
			std::fill(state.SlotOfIndex.begin(), state.SlotOfIndex.end(), RenderWorld::State::NoSlot);
			std::fill(state.SpriteSlotOfIndex.begin(), state.SpriteSlotOfIndex.end(), RenderWorld::State::NoSlot);
			state.SpriteCount = 0;
			state.OutlineCount = 0;
			state.Blended.clear();
			state.PendingMeshes.clear();
			state.NextSequence = 0;
			state.Dirty.clear();
			state.DirtyFlags.clear();
			state.Materials.clear();
			state.MaterialEntries.clear();
			state.FreeMaterials.clear();
			state.MaterialOfAsset.clear();
			state.MaterialOfInline.clear();
			state.DirtyMaterials.clear();
			state.MaterialDirtyFlags.clear();
			state.ReportedValues.clear();
			state.Values.clear();
			++state.ValuesRevision;
			state.WastedValues = 0;
			state.ReportedMaterials.clear();
			state.Groups.clear();
			state.FreeGroups.clear();
			state.GroupOfKey.clear();
			state.MeshRefs.clear();
			++state.LayoutRevision;
			++state.SharedLayoutRevision;
			++state.CountRevision;
			for (std::size_t dense = 0; dense < m_Meshes.Count; ++dense)
			{
				const auto entity = m_Meshes.Entities[dense];
				if (Owned(entity) && m_Worlds.Find(entity) != Pool::NoIndex)
					Add(entity);
			}
			// Sprites in the pool's order, which their blended sort keeps for ties (B0 contract 4).
			for (std::size_t dense = 0; dense < m_Sprites.Count; ++dense)
			{
				const auto entity = m_Sprites.Entities[dense];
				if (Owned(entity) && m_Worlds.Find(entity) != Pool::NoIndex)
					AddSprite(entity);
			}
		}

		// Notes which entities the frame's skins belong to, before any object is written, so that a new character's
		// object starts in its own group.
		void MapSkins()
		{
			auto& state = m_State;
			std::swap(state.SkinnedBefore, state.SkinnedEntities);
			for (const auto entity : state.SkinnedBefore)
				state.SkinOfIndex[IndexOf(entity)] = RenderWorld::State::NoSlot;
			state.SkinnedEntities.clear();
			const auto map = [&state](Entity entity)
			{
				const auto index = IndexOf(entity);
				if (index >= state.SkinOfIndex.size())
					state.SkinOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
				state.SkinOfIndex[index] = static_cast<std::uint32_t>(state.SkinnedEntities.size());
				state.SkinnedEntities.push_back(entity);
			};
			for (const auto& skinned : state.Skins.Meshes)
				map(skinned.Entity);
			for (const auto& wearer : state.Skins.Wearers)
				map(wearer.Entity);
		}

		// Moves the objects whose skin changed into the group that fits: a mesh that began or stopped being skinned, and
		// a crowd unit whose pose moved on.
		void RegroupSkins()
		{
			auto& state = m_State;
			const auto regroup = [&](Entity entity)
			{
				const auto index = IndexOf(entity);
				const auto slot = index < state.SlotOfIndex.size() ? state.SlotOfIndex[index] : RenderWorld::State::NoSlot;
				if (slot == RenderWorld::State::NoSlot || !(state.Entities[slot] == entity))
					return;
				auto& object = state.Objects[slot];
				const auto left = object.Group;
				auto key = state.Groups[left].Key;
				const auto skin = SkinKey(entity, key.Mesh);
				// A unit's mesh that keeps showing a skin stays out of GI's copy, too; any other may have joined or left one.
				if (key.Skin == 0 || skin == 0)
				{
					const auto flags = (object.Flags & ~GpuObjectNoBounce) |
						BounceFlag(entity, m_Meshes.At<ECS::StaticMeshComponent>(m_Meshes.Find(entity)));
					if (flags != object.Flags)
					{
						object.Flags = flags;
						state.MarkDirty(slot);
					}
				}
				if (key.Skin == skin)
					return;
				// Only the group follows the skin, and thousands of crowd units change it in one frame.
				key.Skin = skin;
				const auto group = FindGroup(key, state.Groups[left].OffsetBound);
				++state.Groups[group].Count;
				object.Group = group;
				object.Flags = (object.Flags & ~GpuObjectSkinned) | (skin != 0 ? GpuObjectSkinned : 0u);
				ReleaseGroup(left);
				state.MarkDirty(slot);
			};
			// Most keep a skin from frame to frame, and the second loop has those.
			if (state.CarriedOfIndex.size() < state.SkinOfIndex.size())
				state.CarriedOfIndex.resize(state.SkinOfIndex.size(), 0);
			for (const auto entity : state.SkinnedBefore)
				if (const auto index = IndexOf(entity); state.SkinOfIndex[index] == RenderWorld::State::NoSlot)
				{
					state.CarriedOfIndex[index] = 0;
					regroup(entity);
				}
			const auto meshes = state.Skins.Meshes.size();
			for (std::size_t at = 0; at < state.SkinnedEntities.size(); ++at)
			{
				const auto entity = state.SkinnedEntities[at];
				const auto index = IndexOf(entity);
				// A carried mesh shows no skin and stays out of GI's copy for as long as it is carried; a write of its
				// object in between (ApplyTicks, Reconcile) reads the skins of this frame. Held gear is most of a crowd's.
				const auto carried = static_cast<std::uint8_t>(at >= meshes &&
					state.Skins.Wearers[at - meshes].Skin == SkinWearer::NoSkin);
				if (carried && state.CarriedOfIndex[index])
					continue;
				state.CarriedOfIndex[index] = carried;
				regroup(entity);
			}
			// The groups of shared skins that are no longer kept, once nothing shows them.
			for (std::uint32_t group = 0; group < state.Groups.size(); ++group)
			{
				const auto& entry = state.Groups[group];
				if (!entry.Live || entry.Count != 0 || !entry.Key.IsShared())
					continue;
				const auto place = entry.Key.GetPlace();
				if (place >= state.Skins.Shared.size() || !(state.Skins.Shared[place].Mesh == entry.Key.Mesh))
					RetireGroup(group);
			}
		}

		// Brings one entity's slots in line with its current components.
		void Reconcile(Entity entity)
		{
			ReconcileMesh(entity);
			ReconcileSprite(entity);
		}

		void ReconcileMesh(Entity entity)
		{
			auto& state = m_State;
			const auto index = IndexOf(entity);
			auto slot = index < state.SlotOfIndex.size() ? state.SlotOfIndex[index] : RenderWorld::State::NoSlot;
			if (slot != RenderWorld::State::NoSlot && !(state.Entities[slot] == entity))
			{
				// A destroyed entity's slot index was reused; its own removal entry may follow.
				if (!m_Registry.IsAlive(state.Entities[slot]))
					Remove(slot);
				slot = RenderWorld::State::NoSlot;
			}
			const bool present = m_Registry.IsAlive(entity) && Owned(entity) &&
				m_Meshes.Find(entity) != Pool::NoIndex && m_Worlds.Find(entity) != Pool::NoIndex;
			if (present && slot == RenderWorld::State::NoSlot)
				Add(entity);
			else if (present)
				Write(slot, false, true, true);
			else if (slot != RenderWorld::State::NoSlot)
				Remove(slot);
		}

		void ReconcileSprite(Entity entity)
		{
			auto& state = m_State;
			const auto index = IndexOf(entity);
			auto slot = index < state.SpriteSlotOfIndex.size() ? state.SpriteSlotOfIndex[index] : RenderWorld::State::NoSlot;
			if (slot != RenderWorld::State::NoSlot && !(state.Entities[slot] == entity))
			{
				if (!m_Registry.IsAlive(state.Entities[slot]))
					Remove(slot);
				slot = RenderWorld::State::NoSlot;
			}
			const bool present = m_Registry.IsAlive(entity) && Owned(entity) &&
				m_Sprites.Find(entity) != Pool::NoIndex && m_Worlds.Find(entity) != Pool::NoIndex;
			if (present && slot == RenderWorld::State::NoSlot)
				AddSprite(entity);
			else if (present)
				WriteSprite(slot, false);
			else if (slot != RenderWorld::State::NoSlot)
				Remove(slot);
		}

		// Rebuilds the records of material files that reloaded since their record was built. An
		// edit that switches lighting rewrites the objects using it, whose normal matrices follow it.
		void RefreshMaterials()
		{
			auto& state = m_State;
			for (std::uint32_t slot = 0; slot < state.MaterialEntries.size(); ++slot)
			{
				const auto& entry = state.MaterialEntries[slot];
				if (!entry.Live)
					continue;
				const bool shaderReloaded = entry.ShaderLease.GetId().IsValid() &&
					entry.ShaderLease.GetRevision() != entry.ShaderRevision;
				const bool reloaded = entry.Asset.IsValid() && entry.Lease.GetRevision() != entry.Revision;
				// A texture that arrived from a background load, or reloaded, takes its element (FD-22).
				bool retextured = false;
				for (std::size_t index = 0; index < entry.Textures.size(); ++index)
					retextured = retextured || entry.Textures[index].GetRevision() != entry.TextureRevisions[index];
				if (!reloaded && !shaderReloaded && !retextured)
					continue;
				const auto wasLit = state.Materials[slot].Flags & GpuMaterialLit;
				const auto wasKey = entry.ShaderKey;
				BuildMaterial(slot);
				// Lighting decides the normal matrix, and the shader decides the draw group.
				const bool relit = (state.Materials[slot].Flags & GpuMaterialLit) != wasLit;
				const bool regroup = state.MaterialEntries[slot].ShaderKey != wasKey || shaderReloaded;
				if (relit || regroup)
					for (std::uint32_t object = 0; object < state.Objects.size(); ++object)
						if (state.Objects[object].Material == slot && !state.Sources[object].Sprite)
							Write(object, false, false, false, regroup);
			}
		}

		// Rewrites the objects whose mesh was loading in the background once it has arrived; one whose load
		// failed draws nothing, like any unusable mesh (FD-22).
		void RetryPendingMeshes()
		{
			auto& state = m_State;
			std::erase_if(state.PendingMeshes, [&](Entity entity)
			{
				const auto index = IndexOf(entity);
				const auto slot = index < state.SlotOfIndex.size() ? state.SlotOfIndex[index] : RenderWorld::State::NoSlot;
				if (slot == RenderWorld::State::NoSlot || !(state.Entities[slot] == entity) || !state.Sources[slot].MeshPending)
					return true;
				const auto* lease = m_Resolve ? m_Resolve(state.MeshRefs[slot].Id, AssetKind::Mesh) : nullptr;
				if (lease && lease->GetLoadState() == AssetLoadState::Loading)
					return false;
				state.Sources[slot].MeshPending = false;
				// Forgetting the resolved reference makes the write resolve it again.
				state.MeshRefs[slot] = {};
				Write(slot, false, false, true);
				return true;
			});
		}

		// Rewrites objects whose mesh, world transform or material changed after since. An object whose
		// world alone changed only needs its placement, which touches nothing but its own record, so
		// runs of the mesh pool place objects on the workers (docs/RenderingContentDesign.md, FD-27);
		// every other write stays on the calling thread, in pool order.
		void ApplyTicks(std::uint32_t since, JobSystem* workers)
		{
			auto& state = m_State;
			struct Rewrite
			{
				std::uint32_t Slot;
				bool MaterialChanged;
				bool MeshChanged;
			};
			struct FollowUp
			{
				std::vector<std::uint32_t> Placed;
				std::vector<Rewrite> Rewrites;
				bool Failed = false;
			};
			if (state.DirtyFlags.size() < state.Objects.size())
				state.DirtyFlags.resize(state.Objects.size(), 0);
			const auto run = [&](std::size_t first, std::size_t last, FollowUp& followUp) noexcept
			{
				try
				{
					for (std::size_t dense = first; dense < last; ++dense)
					{
						const auto entity = m_Meshes.Entities[dense];
						const auto index = IndexOf(entity);
						if (index >= state.SlotOfIndex.size())
							continue;
						const auto slot = state.SlotOfIndex[index];
						if (slot == RenderWorld::State::NoSlot || !(state.Entities[slot] == entity))
							continue;
						const auto world = m_Worlds.Find(entity);
						const auto material = m_Materials.Find(entity);
						const bool materialChanged = material != Pool::NoIndex && m_Materials.Ticks[material] > since;
						const bool meshChanged = m_Meshes.Ticks[dense] > since;
						const auto outline = m_Outlines.Find(entity);
						const bool outlineChanged = outline != Pool::NoIndex && m_Outlines.Ticks[outline] > since;
						if (!meshChanged && !materialChanged && !outlineChanged &&
							!(world != Pool::NoIndex && m_Worlds.Ticks[world] > since))
							continue;
						// A hidden non-finite object reports itself when rewritten, so it takes the full write; so does a
						// changed outline, which the outline count follows.
						auto& object = state.Objects[slot];
						if (meshChanged || materialChanged || outlineChanged || (object.Flags & GpuObjectNonFinite) != 0)
						{
							followUp.Rewrites.push_back({ slot, materialChanged, meshChanged });
							continue;
						}
						const auto flags = object.Flags;
						Place(object, m_Worlds.At<ECS::WorldTransformComponent>(world).World);
						// What follows a moving entity is drawn where its placement puts it, and only GI reads the
						// record's own rows, for what it keeps (docs/CrowdsDesign.md, section 18).
						if (object.Flags == flags && (flags & GpuObjectNoBounce) != 0 &&
							state.Placements[slot].Motion != GpuObjectPlacement::NoMotion)
							continue;
						if (!state.DirtyFlags[slot])
						{
							state.DirtyFlags[slot] = 1;
							followUp.Placed.push_back(slot);
						}
					}
				}
				catch (...)
				{
					// Only an allocation failure; Sync clears the world and the next one rebuilds.
					followUp.Failed = true;
				}
			};
			const auto apply = [&](const FollowUp& followUp)
			{
				if (followUp.Failed)
					throw std::bad_alloc();
				state.Dirty.insert(state.Dirty.end(), followUp.Placed.begin(), followUp.Placed.end());
				for (const auto& rewrite : followUp.Rewrites)
					Write(rewrite.Slot, false, rewrite.MaterialChanged, rewrite.MeshChanged);
			};
			constexpr std::size_t RunLength = 256;
			const auto runs = (m_Meshes.Count + RunLength - 1) / RunLength;
			if (!workers || runs <= 1)
			{
				FollowUp followUp;
				run(0, m_Meshes.Count, followUp);
				apply(followUp);
			}
			else
			{
				std::vector<FollowUp> followUps(runs);
				workers->ParallelFor(static_cast<std::uint32_t>(runs), [&](std::uint32_t part) noexcept
				{
					const auto first = part * RunLength;
					run(first, std::min(first + RunLength, m_Meshes.Count), followUps[part]);
				});
				for (const auto& followUp : followUps)
					apply(followUp);
			}
			for (std::size_t dense = 0; dense < m_Sprites.Count; ++dense)
			{
				const auto entity = m_Sprites.Entities[dense];
				const auto index = IndexOf(entity);
				if (index >= state.SpriteSlotOfIndex.size())
					continue;
				const auto slot = state.SpriteSlotOfIndex[index];
				if (slot == RenderWorld::State::NoSlot || !(state.Entities[slot] == entity))
					continue;
				const auto world = m_Worlds.Find(entity);
				if (m_Sprites.Ticks[dense] > since || (world != Pool::NoIndex && m_Worlds.Ticks[world] > since))
					WriteSprite(slot, false);
			}
		}

	private:
		bool Owned(Entity entity) const noexcept
		{
			return m_Owners[IndexOf(entity)] == m_State.SceneId;
		}

		void Add(Entity entity)
		{
			auto& state = m_State;
			const auto slot = static_cast<std::uint32_t>(state.Objects.size());
			state.Objects.emplace_back();
			state.Entities.push_back(entity);
			state.MeshRefs.emplace_back();
			state.Sources.emplace_back();
			state.Placements.emplace_back();
			// The slot may have held another entity's placement on the GPU.
			state.MarkPlacementDirty(slot);
			state.FindSlots.push_back(slot);
			const auto index = IndexOf(entity);
			if (index >= state.SlotOfIndex.size())
				state.SlotOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
			state.SlotOfIndex[index] = slot;
			Write(slot, true, true, true);
		}

		void AddSprite(Entity entity)
		{
			auto& state = m_State;
			const auto slot = static_cast<std::uint32_t>(state.Objects.size());
			state.Objects.emplace_back();
			state.Entities.push_back(entity);
			state.MeshRefs.emplace_back();
			auto& source = state.Sources.emplace_back();
			source.Sprite = true;
			state.Placements.emplace_back().Flags = GpuPlacementSprite;
			state.MarkPlacementDirty(slot);
			state.FindSlots.push_back(slot);
			source.Sequence = state.NextSequence++;
			const auto index = IndexOf(entity);
			if (index >= state.SpriteSlotOfIndex.size())
				state.SpriteSlotOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
			state.SpriteSlotOfIndex[index] = slot;
			++state.SpriteCount;
			WriteSprite(slot, true);
		}

		// Takes a slot out of the blended list; the list's last entry fills the gap.
		void RemoveBlended(std::uint32_t slot) noexcept
		{
			auto& state = m_State;
			const auto position = state.Sources[slot].Blended;
			const auto last = state.Blended.back();
			state.Blended[position] = last;
			state.Sources[last].Blended = position;
			state.Blended.pop_back();
			state.Sources[slot].Blended = RenderWorld::State::NoSlot;
		}

		void Remove(std::uint32_t slot)
		{
			auto& state = m_State;
			ReleaseGroup(state.Objects[slot].Group);
			ReleaseMaterial(state.Objects[slot].Material);
			if (state.Objects[slot].Outline != 0)
				--state.OutlineCount;
			if (state.Sources[slot].Blended != RenderWorld::State::NoSlot)
				RemoveBlended(slot);
			if (state.Sources[slot].Sprite)
			{
				state.SpriteSlotOfIndex[IndexOf(state.Entities[slot])] = RenderWorld::State::NoSlot;
				--state.SpriteCount;
			}
			else
				state.SlotOfIndex[IndexOf(state.Entities[slot])] = RenderWorld::State::NoSlot;
			const auto last = static_cast<std::uint32_t>(state.Objects.size() - 1);
			if (slot != last)
			{
				state.Objects[slot] = state.Objects[last];
				state.Entities[slot] = state.Entities[last];
				state.MeshRefs[slot] = state.MeshRefs[last];
				state.Sources[slot] = state.Sources[last];
				state.Placements[slot] = state.Placements[last];
				state.MarkPlacementDirty(slot);
				// It may have been listed under its old number.
				state.FindSlots.push_back(slot);
				auto& slots = state.Sources[slot].Sprite ? state.SpriteSlotOfIndex : state.SlotOfIndex;
				slots[IndexOf(state.Entities[slot])] = slot;
				if (state.Sources[slot].Blended != RenderWorld::State::NoSlot)
					state.Blended[state.Sources[slot].Blended] = slot;
				state.MarkDirty(slot);
			}
			state.Objects.pop_back();
			state.Entities.pop_back();
			state.MeshRefs.pop_back();
			state.Sources.pop_back();
			state.Placements.pop_back();
			if (state.DirtyFlags.size() > state.Objects.size())
				state.DirtyFlags.resize(state.Objects.size());
			if (state.PlacementDirtyFlags.size() > state.Objects.size())
				state.PlacementDirtyFlags.resize(state.Objects.size());
		}

		void ChangeLayout(const DrawGroupKey& key) noexcept
		{
			++m_State.LayoutRevision;
			if (key.Skin == 0)
				++m_State.SharedLayoutRevision;
		}

		// DrawGroupKey::Skin of an entity drawing `mesh`: not 0 while a character's pose moves that mesh.
		std::uint32_t SkinKey(Entity entity, MeshHandle mesh) const noexcept
		{
			const auto index = IndexOf(entity);
			const auto skin = index < m_State.SkinOfIndex.size() ? m_State.SkinOfIndex[index] : RenderWorld::State::NoSlot;
			if (skin == RenderWorld::State::NoSlot || mesh.IsNull())
				return 0;
			const auto& skins = m_State.Skins;
			if (skin < skins.Meshes.size())
				return skins.Meshes[skin].Entity == entity && skins.Meshes[skin].Mesh == mesh ? index + 1 : 0;
			const auto& wearer = skins.Wearers[skin - skins.Meshes.size()];
			return wearer.Entity == entity && wearer.Skin != SkinWearer::NoSkin && skins.Shared[wearer.Skin].Mesh == mesh ?
				DrawGroupKey::SharedSkinBit | wearer.Skin : 0;
		}

		// GpuObjectNoBounce when an entity's mesh stays out of GI's voxel copy (docs/CrowdsDesign.md, CR4): by its setting,
		// or for the meshes of animated units.
		std::uint32_t BounceFlag(Entity entity, const ECS::StaticMeshComponent& mesh) const noexcept
		{
			if (mesh.Bounce != ECS::MeshBounce::Auto)
				return mesh.Bounce == ECS::MeshBounce::Off ? GpuObjectNoBounce : 0u;
			const auto index = IndexOf(entity);
			const auto skin = index < m_State.SkinOfIndex.size() ? m_State.SkinOfIndex[index] : RenderWorld::State::NoSlot;
			const auto& skins = m_State.Skins;
			if (skin == RenderWorld::State::NoSlot)
				return 0;
			const auto worn = skin < skins.Meshes.size() ? skins.Meshes[skin].Entity : skins.Wearers[skin - skins.Meshes.size()].Entity;
			return worn == entity ? GpuObjectNoBounce : 0u;
		}

		// The group of a key, adding one (from the free list first) for a new key.
		std::uint32_t FindGroup(const DrawGroupKey& key, float offsetBound = 0.0f)
		{
			auto& state = m_State;
			if (const auto found = state.GroupOfKey.find(key); found != state.GroupOfKey.end())
			{
				// A reloaded shader can change its bound; the mesh table carries it to culling.
				if (state.Groups[found->second].OffsetBound != offsetBound)
				{
					state.Groups[found->second].OffsetBound = offsetBound;
					ChangeLayout(key);
				}
				return found->second;
			}
			std::uint32_t group;
			if (!state.FreeGroups.empty())
				group = state.FreeGroups.back();
			else
			{
				group = static_cast<std::uint32_t>(state.Groups.size());
				state.Groups.emplace_back();
			}
			state.GroupOfKey.emplace(key, group);
			if (!state.FreeGroups.empty() && state.FreeGroups.back() == group)
				state.FreeGroups.pop_back();
			state.Groups[group] = { key, 0, offsetBound, true };
			ChangeLayout(key);
			return group;
		}

		// One object fewer in the group; the last one retires it, unless a shared skin keeps it.
		void ReleaseGroup(std::uint32_t group) noexcept
		{
			++m_State.CountRevision;
			auto& entry = m_State.Groups[group];
			if (--entry.Count == 0 && !entry.Key.IsShared())
				RetireGroup(group);
		}

		void RetireGroup(std::uint32_t group) noexcept
		{
			auto& state = m_State;
			auto& entry = state.Groups[group];
			state.GroupOfKey.erase(entry.Key);
			try
			{
				state.FreeGroups.push_back(group);
			}
			catch (...)
			{
				// The slot is not reused; it stays retired.
			}
			ChangeLayout(entry.Key);
			entry = {};
		}

		// A free table slot, its entry live and empty.
		std::uint32_t NewMaterial()
		{
			auto& state = m_State;
			std::uint32_t slot;
			if (!state.FreeMaterials.empty())
			{
				slot = state.FreeMaterials.back();
				state.FreeMaterials.pop_back();
			}
			else
			{
				slot = static_cast<std::uint32_t>(state.Materials.size());
				state.Materials.emplace_back();
				state.MaterialEntries.emplace_back();
			}
			state.MaterialEntries[slot] = {};
			state.MaterialEntries[slot].Live = true;
			return slot;
		}

		// Reports a material whose shader parameters cannot be used, once per material revision.
		void ReportMaterial(const MaterialEntry& entry, const std::string& problem)
		{
			auto& reported = m_State.ReportedMaterials;
			const std::pair key{ entry.Asset, entry.Revision };
			if (std::find(reported.begin(), reported.end(), key) != reported.end())
				return;
			reported.push_back(key);
			Log(LogLevel::Warning, "Material " + entry.Asset.ToString() + " draws with the engine's lit shader: " + problem);
		}

		// Puts a material's parameter block in State::Values, aligned to its own size so shaders index
		// it as one struct; any change uploads the values again (B0 contract 7).
		void PlaceValues(MaterialEntry& entry, const std::vector<Vec4>& block)
		{
			auto& state = m_State;
			const auto count = static_cast<std::uint32_t>(block.size());
			if (entry.ValueCount != count)
			{
				state.WastedValues += entry.ValueCount;
				entry.ValueOffset = 0;
				entry.ValueCount = count;
				if (count != 0)
				{
					const auto offset = (state.Values.size() + count - 1) / count * count;
					state.Values.resize(offset + count);
					entry.ValueOffset = static_cast<std::uint32_t>(offset);
				}
			}
			std::copy(block.begin(), block.end(), state.Values.begin() + entry.ValueOffset);
			++state.ValuesRevision;
			// Blocks left behind by moved materials are reclaimed once they outweigh the live ones.
			if (state.WastedValues > 1024 && state.WastedValues * 2 > state.Values.size())
				CompactValues();
		}

		void CompactValues()
		{
			auto& state = m_State;
			std::vector<Vec4> packed;
			for (std::uint32_t slot = 0; slot < state.MaterialEntries.size(); ++slot)
			{
				auto& entry = state.MaterialEntries[slot];
				if (!entry.Live || entry.ValueCount == 0)
					continue;
				const auto offset = (packed.size() + entry.ValueCount - 1) / entry.ValueCount * entry.ValueCount;
				packed.resize(offset + entry.ValueCount);
				std::copy_n(state.Values.begin() + entry.ValueOffset, entry.ValueCount, packed.begin() + offset);
				entry.ValueOffset = static_cast<std::uint32_t>(offset);
				state.Materials[slot].ValueOffset = entry.ValueOffset;
				state.MarkMaterialDirty(slot);
			}
			state.Values = std::move(packed);
			state.WastedValues = 0;
			++state.ValuesRevision;
		}

		// Packs a shader material's parameters in the shader's order, checking the file's names against
		// the shader's, and lists its named textures in declaration order. Returns the problem, or an empty string.
		std::string PackParameters(const MaterialDefinition& definition, const MaterialShader& shader,
			std::vector<Vec4>& block, std::array<AssetId, MaterialDefinition::TextureSlots>& named)
		{
			const auto find = [&](const std::string& name, MaterialParameter::Kind kind) -> const MaterialParameter*
			{
				for (const auto& parameter : shader.Parameters)
					if (parameter.Name == name && (parameter.Type == MaterialParameter::Kind::Value) == (kind == MaterialParameter::Kind::Value))
						return &parameter;
				return nullptr;
			};
			for (const auto& [name, value] : definition.Values)
				if (!find(name, MaterialParameter::Kind::Value))
					return "value " + name + " is not a value of its shader";
			for (const auto& [name, texture] : definition.NamedTextures)
				if (!find(name, MaterialParameter::Kind::ClampTexture))
					return "texture " + name + " is not a texture of its shader";
			block.assign(shader.Parameters.size(), Vec4{});
			named = {};
			std::size_t texture = 0;
			for (std::size_t index = 0; index < shader.Parameters.size(); ++index)
			{
				const auto& parameter = shader.Parameters[index];
				if (parameter.Type == MaterialParameter::Kind::Value)
				{
					for (const auto& [name, value] : definition.Values)
						if (name == parameter.Name)
							block[index] = value;
					continue;
				}
				// The parameter's type picks its sampler in RavenSample, so only the element is packed.
				for (const auto& [name, id] : definition.NamedTextures)
					if (name == parameter.Name)
						named.at(texture) = id;
				++texture;
			}
			return {};
		}

		// Fills a slot's record from its file or inline values, leasing the textures it samples and, for a
		// shader material, its shader with a packed parameter block.
		void BuildMaterial(std::uint32_t slot)
		{
			auto& state = m_State;
			auto& entry = state.MaterialEntries[slot];
			GpuMaterialData record;
			std::array<AssetId, MaterialDefinition::TextureSlots> textures{};
			std::array<AssetId, MaterialDefinition::TextureSlots> named{};
			std::array<std::uint32_t, MaterialDefinition::TextureSlots> samplers{};
			std::vector<Vec4> block;
			entry.ShaderLease = {};
			entry.ShaderRevision = 0;
			entry.ShaderKey = 0;
			const auto* file = entry.Asset.IsValid() ? entry.Lease.GetMaterial() : nullptr;
			if (entry.Asset.IsValid() && !file)
			{
				// A material file loading in the background draws white, lit and untextured until it
				// arrives (FD-22).
				record.BaseColor = { 1.0f, 1.0f, 1.0f, 1.0f };
				record.Flags = GpuMaterialLit;
				entry.Revision = entry.Lease.GetRevision();
			}
			else if (file)
			{
				const auto& definition = *file;
				record.BaseColor = definition.BaseColor;
				textures = definition.Textures;
				for (std::size_t index = 0; index < samplers.size(); ++index)
					samplers[index] = definition.Repeat[index] ? 1u : 0u;
				record.Flags = definition.Lit ? GpuMaterialLit : 0u;
				record.Surface = { definition.Metallic, definition.Roughness, definition.NormalScale,
					definition.OcclusionStrength };
				record.Emissive = { definition.Emissive.X, definition.Emissive.Y, definition.Emissive.Z,
					definition.EmissiveLuminance };
				record.UvTransform = definition.UvTransform;
				if (definition.AlphaCutoff > 0.0f)
				{
					record.Flags |= GpuMaterialCutout;
					record.AlphaCutoff = definition.AlphaCutoff;
				}
				entry.Revision = entry.Lease.GetRevision();
				const auto* loading = definition.Shader.IsValid() && m_Resolve ? m_Resolve(definition.Shader, AssetKind::Shader)
					: nullptr;
				if (loading && loading->GetLoadState() == AssetLoadState::Loading)
				{
					// The engine's lit shader draws until the shader arrives; its revision event regroups.
					entry.ShaderLease = *loading;
					entry.ShaderRevision = loading->GetRevision();
				}
				else if (definition.Shader.IsValid())
				{
					const auto* lease = loading;
					const auto* shader = lease ? lease->GetMaterialShader() : nullptr;
					// The file's own maps keep their slots; the named textures reach the shader through its
					// parameter block (V10 exit check: they used to take the maps' slots).
					std::string problem = shader ? PackParameters(definition, *shader, block, named)
						: "its shader " + definition.Shader.ToString() + " cannot be used";
					if (problem.empty())
					{
						entry.ShaderLease = *lease;
						entry.ShaderRevision = lease->GetRevision();
						entry.ShaderKey = m_ResolveShader ? m_ResolveShader(*lease) : 0u;
					}
					else
					{
						block.clear();
						named = {};
						ReportMaterial(entry, problem);
					}
				}
			}
			else
			{
				record.BaseColor = entry.InlineColor;
				textures[0] = entry.Inline.Texture;
				record.Flags = entry.Inline.Lit ? GpuMaterialLit : 0u;
			}
			// Leases the texture and returns its bindless element. Element 0 is the context's white texture (G4),
			// which a texture still loading samples until it arrives (FD-22).
			const auto lease = [&](std::size_t index, AssetId id) -> std::uint32_t
			{
				entry.Textures[index] = {};
				std::uint32_t element = 0;
				if (const auto* found = id.IsValid() && m_Resolve ? m_Resolve(id, AssetKind::Texture) : nullptr)
				{
					entry.Textures[index] = *found;
					element = found->IsReady() ? found->GetTexture().GetBindlessIndex() : 0u;
				}
				entry.TextureRevisions[index] = entry.Textures[index].GetRevision();
				return element;
			};
			for (std::size_t index = 0; index < textures.size(); ++index)
			{
				record.Textures[index] = lease(index, textures[index]);
				record.Samplers[index] = samplers[index];
			}
			std::array<std::uint32_t, MaterialDefinition::TextureSlots> namedElements{};
			for (std::size_t index = 0; index < named.size(); ++index)
				namedElements[index] = lease(MaterialEntry::MapLeases + index, named[index]);
			// A texture parameter's first word is its bindless element.
			if (const auto* shader = entry.ShaderLease.GetMaterialShader())
			{
				std::size_t texture = 0;
				for (std::size_t index = 0; index < shader->Parameters.size(); ++index)
					if (shader->Parameters[index].Type != MaterialParameter::Kind::Value)
						std::memcpy(&block[index].X, &namedElements.at(texture++), sizeof(std::uint32_t));
			}
			PlaceValues(entry, block);
			record.ValueOffset = entry.ValueOffset;
			record.ValueCount = entry.ValueCount;
			state.Materials[slot] = record;
			state.MarkMaterialDirty(slot);
		}

		// The table slot of an entity's material, taking one use of it (B0 contract 6). A material
		// file is keyed by its ID; without one, or when the file cannot be used, the inline values
		// are the key. Only a new key resolves leases.
		std::uint32_t AcquireMaterial(Entity entity, bool& nonFinite)
		{
			auto& state = m_State;
			const auto dense = m_Materials.Find(entity);
			const auto component = dense == Pool::NoIndex ? ECS::MaterialComponent{}
				: m_Materials.At<ECS::MaterialComponent>(dense);
			std::uint32_t slot = RenderWorld::State::NoSlot;
			if (component.Material.IsValid())
			{
				if (const auto found = state.MaterialOfAsset.find(component.Material.Id); found != state.MaterialOfAsset.end())
					slot = found->second;
				else if (const auto* lease = m_Resolve ? m_Resolve(component.Material.Id, AssetKind::Material) : nullptr;
					lease && (lease->GetMaterial() || lease->GetLoadState() == AssetLoadState::Loading))
				{
					slot = NewMaterial();
					auto& entry = state.MaterialEntries[slot];
					entry.Asset = component.Material.Id;
					entry.Lease = *lease;
					state.MaterialOfAsset.emplace(entry.Asset, slot);
					BuildMaterial(slot);
				}
			}
			if (slot != RenderWorld::State::NoSlot)
			{
				++state.MaterialEntries[slot].Users;
				return slot;
			}
			// Non-finite inline values never enter the table; the object is hidden instead.
			nonFinite = !IsFinite(component.BaseColor);
			return AcquireInline(nonFinite ? Vec4{ 1.0f, 1.0f, 1.0f, 1.0f } : component.BaseColor,
				component.BaseColorTexture.Id, component.Lit);
		}

		// The table slot of one set of inline values, taking one use of it; equal values share an entry.
		std::uint32_t AcquireInline(Vec4 color, AssetId texture, bool lit)
		{
			auto& state = m_State;
			InlineMaterialKey key;
			std::memcpy(key.Color.data(), &color, sizeof(key.Color));
			key.Texture = texture;
			key.Lit = lit;
			std::uint32_t slot;
			if (const auto found = state.MaterialOfInline.find(key); found != state.MaterialOfInline.end())
				slot = found->second;
			else
			{
				slot = NewMaterial();
				auto& entry = state.MaterialEntries[slot];
				entry.Inline = key;
				entry.InlineColor = color;
				state.MaterialOfInline.emplace(key, slot);
				BuildMaterial(slot);
			}
			++state.MaterialEntries[slot].Users;
			return slot;
		}

		// One object fewer uses the slot; the last one frees it and its leases.
		void ReleaseMaterial(std::uint32_t slot) noexcept
		{
			auto& state = m_State;
			auto& entry = state.MaterialEntries[slot];
			if (--entry.Users != 0)
				return;
			if (entry.Asset.IsValid())
				state.MaterialOfAsset.erase(entry.Asset);
			else
				state.MaterialOfInline.erase(entry.Inline);
			state.WastedValues += entry.ValueCount;
			entry = {};
			try
			{
				state.FreeMaterials.push_back(slot);
			}
			catch (...)
			{
				// The slot is not reused.
			}
		}

		void ReportNonFinite(Entity entity)
		{
			auto& reported = m_State.ReportedValues;
			if (std::find(reported.begin(), reported.end(), entity) != reported.end())
				return;
			reported.push_back(entity);
			Log(LogLevel::Warning, "An object's Tint or material values are not finite numbers; it is hidden until they are");
		}

		// The world-dependent part of a mesh object's record: placement, the normal matrix for lit
		// materials, and hiding what cannot be drawn. Reads only the object and the material table.
		// The editor's marks on entity (RenderWorld::State::Mark*).
		std::uint8_t MarksOf(Entity entity) const noexcept
		{
			const auto found = m_State.EditorMarks.find(IndexOf(entity));
			return found != m_State.EditorMarks.end() && found->second.Entity == entity ? found->second.Flags : 0u;
		}

		void Place(GpuObjectData& object, const Mat4& world) const noexcept
		{
			const bool hidden = (object.Flags & GpuObjectEditorHidden) != 0 || !IsDrawable(world);
			object.Flags = (object.Flags & (GpuObjectShadowBits | GpuObjectEditorHidden | GpuObjectSkinned |
				GpuObjectNoBounce)) |
				(hidden ? GpuObjectHidden : 0u);
			for (std::size_t row = 0; row < 3; ++row)
				object.WorldRows[row] = { world(row, 0), world(row, 1), world(row, 2), world(row, 3) };
			// Only drawable lit objects pay for the normal matrix. A collapsed or out-of-range
			// transform rasterizes nothing, so hiding it is exact.
			Mat4 normal = Mat4::Identity();
			if ((object.Flags & GpuObjectHidden) == 0 && (m_State.Materials[object.Material].Flags & GpuMaterialLit) != 0 &&
				!TryNormalMatrix(world, normal))
			{
				object.Flags |= GpuObjectHidden;
				normal = Mat4::Identity();
			}
			for (std::size_t column = 0; column < 3; ++column)
				object.NormalToWorld[column] = { normal(0, column), normal(1, column), normal(2, column), 0.0f };
		}

		// Only an added object or a changed mesh component resolves its mesh reference.
		void Write(std::uint32_t slot, bool added, bool materialChanged, bool meshChanged, bool regroup = false)
		{
			auto& state = m_State;
			const auto entity = state.Entities[slot];
			const auto& mesh = m_Meshes.At<ECS::StaticMeshComponent>(m_Meshes.Find(entity));
			const auto& world = m_Worlds.At<ECS::WorldTransformComponent>(m_Worlds.Find(entity)).World;
			auto& object = state.Objects[slot];
			// Resolve everything that can fail before the group counts change.
			bool nonFinite = !added && !materialChanged && (object.Flags & GpuObjectNonFinite) != 0;
			const auto material = added || materialChanged ? AcquireMaterial(entity, nonFinite) : object.Material;
			auto group = object.Group;
			if (added || materialChanged || meshChanged || regroup)
			{
				// A write that kept the mesh reference (a Tint edit) reuses the resolved handle.
				auto& reference = state.MeshRefs[slot];
				const bool resolve = added || !(reference == mesh.Mesh);
				const auto handle = resolve ? (m_ResolveMesh ? m_ResolveMesh(entity, mesh.Mesh) : MeshHandle{})
					: state.Groups[object.Group].Key.Mesh;
				// A mesh loading in the background draws nothing and is retried until it arrives (FD-22).
				if (resolve)
				{
					const auto* lease = handle.IsNull() && mesh.Mesh.IsValid() && m_Resolve ? m_Resolve(mesh.Mesh.Id, AssetKind::Mesh)
						: nullptr;
					const bool pending = lease && lease->GetLoadState() == AssetLoadState::Loading;
					if (pending && !state.Sources[slot].MeshPending)
						state.PendingMeshes.push_back(entity);
					state.Sources[slot].MeshPending = pending;
				}
				// The material's shader picks the pipeline (B0 contract 7).
				const auto& entry = state.MaterialEntries[material];
				const auto* shader = entry.ShaderLease.GetMaterialShader();
				const float bound = shader ? shader->OffsetBound : 0.0f;
				DrawPipelineKey pipeline;
				pipeline.Shader = entry.ShaderKey;
				pipeline.Offset = bound > 0.0f ? 1 : 0;
				// Cut-out materials draw with the pipeline that discards (docs/VisualQualityDesign.md, V2).
				pipeline.Blend = (state.Materials[material].Flags & GpuMaterialCutout) != 0 ? DrawBlendCutout : DrawBlendOpaque;
				group = FindGroup({ pipeline, handle, SkinKey(entity, handle) }, bound);
				reference = mesh.Mesh;
			}
			if (added)
			{
				++state.Groups[group].Count;
				++state.CountRevision;
			}
			else if (group != object.Group)
			{
				++state.Groups[group].Count;
				ReleaseGroup(object.Group);
			}
			if (!added && materialChanged)
				ReleaseMaterial(object.Material);
			object.Group = group;
			object.Material = material;
			object.Tint = mesh.Tint;
			// The editor's marks (docs/EditorDesign.md, section 3.5): its selection outline, and hiding.
			const auto marks = MarksOf(entity);
			object.Flags = (mesh.Shadows == ECS::MeshShadows::Off ? GpuObjectNoShadow :
				mesh.Shadows == ECS::MeshShadows::Only ? GpuObjectShadowOnly : 0u) |
				((marks & RenderWorld::State::MarkHidden) != 0 ? GpuObjectEditorHidden : 0u) |
				(state.Groups[group].Key.Skin != 0 ? GpuObjectSkinned : 0u) | BounceFlag(entity, mesh);
			// The outline (V8), which the count of outlined objects follows.
			const auto outline = m_Outlines.Find(entity);
			const auto outlineWord = (marks & RenderWorld::State::MarkSelected) != 0 ? state.SelectionOutline :
				outline == Pool::NoIndex ? 0u : PackOutline(m_Outlines.At<ECS::OutlineComponent>(outline));
			state.OutlineCount = state.OutlineCount - (object.Outline != 0 ? 1u : 0u) + (outlineWord != 0 ? 1u : 0u);
			object.Outline = outlineWord;
			nonFinite = nonFinite || !IsFinite(mesh.Tint);
			if (nonFinite)
				ReportNonFinite(entity);
			Place(object, world);
			if (nonFinite)
				object.Flags |= GpuObjectHidden | GpuObjectNonFinite;
			state.MarkDirty(slot);
		}

		// A sprite's record (B0 contract 4): the shared quad placed by its size and pivot, an unlit
		// material of its texture, and the blend class that picks its pipeline and path.
		void WriteSprite(std::uint32_t slot, bool added)
		{
			auto& state = m_State;
			const auto entity = state.Entities[slot];
			const auto& sprite = m_Sprites.At<ECS::SpriteComponent>(m_Sprites.Find(entity));
			const auto& world = m_Worlds.At<ECS::WorldTransformComponent>(m_Worlds.Find(entity)).World;
			auto& object = state.Objects[slot];
			// The texture on white, unlit: shared with every equal inline material. Only a new texture
			// resolves a lease.
			const bool retexture = added || !(state.MaterialEntries[object.Material].Inline.Texture == sprite.Texture.Id);
			const auto material = retexture ? AcquireInline({ 1.0f, 1.0f, 1.0f, 1.0f }, sprite.Texture.Id, false)
				: object.Material;
			const bool known = sprite.BlendMode == ECS::SpriteBlendMode::Opaque ||
				sprite.BlendMode == ECS::SpriteBlendMode::Cutout || sprite.BlendMode == ECS::SpriteBlendMode::Alpha;
			DrawGroupKey key;
			key.Pipeline.Kind = DrawKindSprite;
			key.Pipeline.Blend = sprite.BlendMode == ECS::SpriteBlendMode::Cutout ? DrawBlendCutout
				: sprite.BlendMode == ECS::SpriteBlendMode::Alpha ? DrawBlendAlpha : DrawBlendOpaque;
			key.Mesh = state.SpriteMesh;
			const auto group = !added && state.Groups[object.Group].Key == key ? object.Group : FindGroup(key);
			if (added)
			{
				++state.Groups[group].Count;
				++state.CountRevision;
			}
			else if (group != object.Group)
			{
				++state.Groups[group].Count;
				ReleaseGroup(object.Group);
			}
			if (!added && retexture)
				ReleaseMaterial(object.Material);
			object.Group = group;
			object.Material = material;
			object.Tint = sprite.Tint;
			// Size and pivot place the unit quad (X across, Z up) relative to the entity.
			const Mat4 model = world * SpriteLocal(sprite);
			for (std::size_t row = 0; row < 3; ++row)
				object.WorldRows[row] = { model(row, 0), model(row, 1), model(row, 2), model(row, 3) };
			object.NormalToWorld = { sprite.UvRect, Vec4{}, Vec4{} };
			// A sprite without a usable texture, or with an unknown blend mode, draws nothing, as before.
			const bool textured = sprite.Texture.IsValid() && state.MaterialEntries[material].Textures[0].GetId().IsValid();
			object.Flags = known && textured && IsDrawable(world) && IsDrawable(model) ? 0u : GpuObjectHidden;
			if (!IsFinite(sprite.Tint) || !IsFinite(sprite.UvRect))
			{
				ReportNonFinite(entity);
				object.Flags |= GpuObjectHidden | GpuObjectNonFinite;
			}
			if ((MarksOf(entity) & RenderWorld::State::MarkHidden) != 0)
				object.Flags |= GpuObjectHidden | GpuObjectEditorHidden;
			auto& source = state.Sources[slot];
			source.SortLayer = sprite.SortLayer;
			source.SortOrder = sprite.SortOrder;
			const bool blended = key.Pipeline.Blend == DrawBlendAlpha;
			if (blended && source.Blended == RenderWorld::State::NoSlot)
			{
				source.Blended = static_cast<std::uint32_t>(state.Blended.size());
				state.Blended.push_back(slot);
			}
			else if (!blended && source.Blended != RenderWorld::State::NoSlot)
				RemoveBlended(slot);
			state.MarkDirty(slot);
		}

		// The motion slot of the moving entity at or above `entity`, or NoMotion.
		std::uint32_t FindMotion(Entity entity) const noexcept
		{
			const auto& state = m_State;
			for (auto at = entity; !at.IsNull();)
			{
				const auto index = IndexOf(at);
				if (index < state.MotionOfIndex.size() && state.MotionOfIndex[index] != RenderWorld::State::NoSlot &&
					state.MotionEntities[state.MotionOfIndex[index]] == at)
					return state.MotionOfIndex[index];
				const auto* node = m_Scene.FindNode(at);
				if (!node)
					break;
				at = node->Parent;
			}
			return GpuObjectPlacement::NoMotion;
		}

		// The transforms and joint places from just below `root` down to `entity`, composed as the world pass composes
		// them; false when one is missing.
		bool ComposeBelow(Entity entity, Entity root, Mat4& result) const noexcept
		{
			bool first = true;
			for (auto at = entity; !(at == root);)
			{
				const auto* node = m_Scene.FindNode(at);
				const auto local = m_Transforms.Find(at);
				if (!node || node->Parent.IsNull() || local == Pool::NoIndex)
					return false;
				const auto place = m_Places.Find(at);
				const Mat4 joint = place != Pool::NoIndex ? m_Places.At<const ECS::JointPlaceComponent>(place).Joint :
					Mat4::Identity();
				const Mat4 step = Scene::ComposeLocal(joint, m_Transforms.At<const ECS::TransformComponent>(local));
				result = first ? step : step * result;
				first = false;
				at = node->Parent;
			}
			if (first)
				result = Mat4::Identity();
			return true;
		}

		// The interpolator entry of an entity, among those the motions were last found with.
		const TransformInterpolator::Entry* EntryOf(Entity entity) const noexcept
		{
			const auto& state = m_State;
			const auto index = IndexOf(entity);
			if (!state.Moving || index >= state.EntryOfIndex.size() || state.EntryOfIndex[index] == RenderWorld::State::NoSlot)
				return nullptr;
			const auto& entry = state.Moving->GetEntries()[state.EntryOfIndex[index]];
			return entry.Target == entity ? &entry : nullptr;
		}

		// The entity's world at the start of the latest step: its world, unless it or something above it moves.
		Mat4 StartWorld(Entity entity) const noexcept
		{
			const auto* node = m_Scene.FindNode(entity);
			const auto* entry = EntryOf(entity);
			bool movingAbove = false;
			for (const auto* above = node; !movingAbove && above && !above->Parent.IsNull();)
			{
				movingAbove = EntryOf(above->Parent) != nullptr;
				above = m_Scene.FindNode(above->Parent);
			}
			const auto world = m_Worlds.Find(entity);
			if (!entry && !movingAbove)
				return world != Pool::NoIndex ? m_Worlds.At<const ECS::WorldTransformComponent>(world).World : Mat4::Identity();
			Mat4 base = Mat4::Identity();
			if (node && !node->Parent.IsNull())
			{
				base = StartWorld(node->Parent);
				if (const auto place = m_Places.Find(entity); place != Pool::NoIndex)
					base = base * m_Places.At<const ECS::JointPlaceComponent>(place).Joint;
			}
			const auto local = m_Transforms.Find(entity);
			if (entry)
				return Scene::ComposeLocal(base, entry->Previous);
			return local != Pool::NoIndex ? Scene::ComposeLocal(base, m_Transforms.At<const ECS::TransformComponent>(local)) :
				base;
		}

		// A motion root's world at the start and the end of the latest step: an entity the interpolator follows, or one
		// that holds what is drawn at its joints (then still, unless something above it moves).
		GpuMotion MotionOf(Entity entity) const noexcept
		{
			const auto world = m_Worlds.Find(entity);
			const auto to = RowsOf(world != Pool::NoIndex ? m_Worlds.At<const ECS::WorldTransformComponent>(world).World :
				Mat4::Identity());
			// Moved after the steps (a teleport in Update): drawn where it is, and blended from there after the next step.
			if (const auto* entry = EntryOf(entity))
			{
				const auto local = m_Transforms.Find(entity);
				if (local == Pool::NoIndex || std::memcmp(&m_Transforms.At<const ECS::TransformComponent>(local),
					&entry->Current, sizeof(entry->Current)) != 0)
					return { to, to };
				// Still, with nothing above it: no need to compose where it was.
				if (std::memcmp(&entry->Previous, &entry->Current, sizeof(entry->Current)) == 0)
					if (const auto* node = m_Scene.FindNode(entity); !node || node->Parent.IsNull())
						return { to, to };
			}
			return { RowsOf(StartWorld(entity)), to };
		}

		void FreeMotion(std::uint32_t slot)
		{
			auto& state = m_State;
			const auto entity = state.MotionEntities[slot];
			const auto index = IndexOf(entity);
			if (index < state.MotionOfIndex.size() && state.MotionOfIndex[index] == slot)
				state.MotionOfIndex[index] = RenderWorld::State::NoSlot;
			state.MotionEntities[slot] = {};
			state.Motions[slot] = {};
			state.FreeMotions.push_back(slot);
			// What it moved, if it is still there, moves with whatever is above it now.
			FindBelow(entity);
		}

		// The motion slot of a root, given one when it has none.
		std::uint32_t TakeMotion(Entity entity, bool& changed)
		{
			auto& state = m_State;
			const auto index = IndexOf(entity);
			if (index >= state.MotionOfIndex.size())
				state.MotionOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
			auto slot = state.MotionOfIndex[index];
			if (slot != RenderWorld::State::NoSlot && state.MotionEntities[slot] == entity)
				return slot;
			if (!state.FreeMotions.empty())
			{
				slot = state.FreeMotions.back();
				state.FreeMotions.pop_back();
			}
			else
			{
				slot = static_cast<std::uint32_t>(state.Motions.size());
				state.Motions.emplace_back();
				state.MotionEntities.emplace_back();
			}
			state.MotionEntities[slot] = entity;
			state.MotionOfIndex[index] = slot;
			FindBelow(entity);
			changed = true;
			return slot;
		}

		// Who is held at which position, from what SetHeld gave. Only what is held at another position, or newly or no
		// longer held, has its root found again.
		void RefreshHeld()
		{
			auto& state = m_State;
			state.HeldSeen = state.HeldRevision;
			if (state.HeldBeforeOfIndex.size() < state.HeldOfIndex.size())
				state.HeldBeforeOfIndex.resize(state.HeldOfIndex.size(), RenderWorld::State::NoSlot);
			for (const auto entity : state.HeldIndices)
			{
				state.HeldBeforeOfIndex[entity] = state.HeldOfIndex[entity];
				state.HeldOfIndex[entity] = RenderWorld::State::NoSlot;
			}
			std::swap(state.HeldIndices, state.HeldBeforeIndices);
			state.HeldIndices.clear();
			for (std::uint32_t at = 0; at < state.HeldEntities.size(); ++at)
				if (const auto entity = state.HeldEntities[at]; !entity.IsNull() && m_Registry.IsAlive(entity) && Owned(entity))
				{
					const auto index = IndexOf(entity);
					if (index >= state.HeldOfIndex.size())
						state.HeldOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
					state.HeldOfIndex[index] = at;
					state.HeldIndices.push_back(index);
				}
			const auto before = [&](std::uint32_t index)
			{
				return index < state.HeldBeforeOfIndex.size() ? state.HeldBeforeOfIndex[index] : RenderWorld::State::NoSlot;
			};
			for (const auto index : state.HeldIndices)
				if (before(index) != state.HeldOfIndex[index])
					FindIndex(index);
			for (const auto index : state.HeldBeforeIndices)
			{
				if (index >= state.HeldOfIndex.size() || state.HeldOfIndex[index] != before(index))
					FindIndex(index);
				state.HeldBeforeOfIndex[index] = RenderWorld::State::NoSlot;
			}
			state.HeldBeforeIndices.clear();
		}

		// Which entities are motion roots: those the interpolator follows and those that hold something drawn at a joint.
		// True when a root came or went.
		bool FindMotionRoots()
		{
			auto& state = m_State;
			const auto* moving = state.Moving;
			bool changed = false;
			for (const auto index : state.EntryIndices)
				state.EntryOfIndex[index] = RenderWorld::State::NoSlot;
			state.EntryIndices.clear();
			state.RootScratch.clear();
			state.SeenScratch.assign(state.MotionEntities.size(), 0);
			const auto root = [&](Entity entity)
			{
				const auto slot = TakeMotion(entity, changed);
				if (slot >= state.SeenScratch.size())
					state.SeenScratch.resize(slot + 1, 0);
				if (!state.SeenScratch[slot])
					state.RootScratch.push_back(slot);
				state.SeenScratch[slot] = 1;
			};
			const auto entries = moving ? moving->GetEntries() : std::span<const TransformInterpolator::Entry>{};
			for (std::uint32_t at = 0; at < entries.size(); ++at)
			{
				const auto entity = entries[at].Target;
				if (!entries[at].HasCurrent || !m_Registry.IsAlive(entity) || !Owned(entity))
					continue;
				const auto index = IndexOf(entity);
				if (index >= state.EntryOfIndex.size())
					state.EntryOfIndex.resize(index + 1, RenderWorld::State::NoSlot);
				state.EntryOfIndex[index] = at;
				state.EntryIndices.push_back(index);
				root(entity);
			}
			// What holds something drawn at a joint is placed by itself, whether or not it moves.
			for (const auto index : state.HeldIndices)
				if (const auto* node = m_Scene.FindNode(state.HeldEntities[state.HeldOfIndex[index]]); node && !node->Parent.IsNull())
					root(node->Parent);
			for (std::uint32_t slot = 0; slot < state.MotionEntities.size(); ++slot)
				if ((slot >= state.SeenScratch.size() || !state.SeenScratch[slot]) && !state.MotionEntities[slot].IsNull())
				{
					FreeMotion(slot);
					changed = true;
				}
			return changed;
		}

		// The motion roots and their two steps: found again, and all of them placed, when the interpolator's steps or
		// what is held changed; on other frames only those whose world moved since, which are drawn where they are.
		void UpdateMotions(std::uint32_t since, JobSystem* workers)
		{
			auto& state = m_State;
			const auto* moving = state.Moving;
			bool changed = false;
			const auto movingRevision = moving ? moving->GetRevision() : ~0ull;
			const auto members = moving ? moving->GetMembersRevision() : ~0ull;
			// Who the roots are changes rarely: only then are they found again, one by one.
			const bool regroup = members != state.MembersSeen || state.HeldRevision != state.HeldSeen;
			if (regroup)
			{
				state.MembersSeen = members;
				if (state.HeldRevision != state.HeldSeen)
					RefreshHeld();
				changed = FindMotionRoots();
			}
			// Where they are changes with every step: then all of them are placed again, on the workers.
			if (regroup || movingRevision != state.MovingRevision)
			{
				state.MovingRevision = movingRevision;
				std::atomic<bool> any = false;
				const auto count = static_cast<std::uint32_t>(state.RootScratch.size());
				const auto run = [&](std::uint32_t part) noexcept
				{
					const auto first = part * PlacementRun;
					bool rewritten = false;
					for (auto at = first; at < std::min(first + PlacementRun, count); ++at)
					{
						const auto slot = state.RootScratch[at];
						const auto motion = MotionOf(state.MotionEntities[slot]);
						if (!SameRecord(motion, state.Motions[slot]))
						{
							state.Motions[slot] = motion;
							rewritten = true;
						}
					}
					if (rewritten)
						any.store(true, std::memory_order_relaxed);
				};
				const auto parts = (count + PlacementRun - 1) / PlacementRun;
				if (workers && parts > 1)
					workers->ParallelFor(parts, run);
				else
					for (std::uint32_t part = 0; part < parts; ++part)
						run(part);
				changed = changed || any.load(std::memory_order_relaxed);
			}
			else
				for (std::uint32_t slot = 0; slot < state.MotionEntities.size(); ++slot)
				{
					const auto entity = state.MotionEntities[slot];
					const auto world = entity.IsNull() ? Pool::NoIndex : m_Worlds.Find(entity);
					if (world == Pool::NoIndex || m_Worlds.Ticks[world] <= since)
						continue;
					const auto rows = RowsOf(m_Worlds.At<const ECS::WorldTransformComponent>(world).World);
					const GpuMotion still{ rows, rows };
					if (!SameRecord(still, state.Motions[slot]))
					{
						state.Motions[slot] = still;
						changed = true;
					}
				}
			if (changed)
				++state.MotionsRevision;
		}

		// The held position of an entity drawn at a joint (SetHeld), or NoSlot.
		std::uint32_t HeldOf(Entity entity) const noexcept
		{
			const auto& state = m_State;
			const auto index = IndexOf(entity);
			if (index >= state.HeldOfIndex.size() || state.HeldOfIndex[index] == RenderWorld::State::NoSlot)
				return RenderWorld::State::NoSlot;
			const auto at = state.HeldOfIndex[index];
			return at < state.HeldEntities.size() && state.HeldEntities[at] == entity ? at : RenderWorld::State::NoSlot;
		}

	public:
		// Where what moves between steps, and what stands on it, is drawn (docs/CrowdsDesign.md, section 18): each slot
		// follows the motion root at or above it, at the offset its transforms and joint places put it; what is held at a
		// joint follows its parent, at the joint the frame draws.
		void UpdatePlacements(std::uint32_t since, JobSystem* workers)
		{
			auto& state = m_State;
			state.HeldJoints.assign(state.HeldInput.begin(), state.HeldInput.end());
			UpdateMotions(since, workers);
			// Below whatever was linked elsewhere since the last Sync, unless the scene no longer keeps all of them.
			const bool findRoots = state.RootsStale || state.RelinkedSeen < m_Scene.m_RelinkedBase;
			if (!findRoots)
				for (auto at = state.RelinkedSeen - m_Scene.m_RelinkedBase; at < m_Scene.m_Relinked.size(); ++at)
					FindBelow(m_Scene.m_Relinked[at]);
			state.RootsStale = false;
			state.RelinkedSeen = m_Scene.m_RelinkedBase + m_Scene.m_Relinked.size();
			// Moved without a tick, or put back so after the last frame.
			const bool unstamped = state.MovedUnstamped || state.MovedUnstampedBefore;
			state.MovedUnstampedBefore = state.MovedUnstamped;
			state.MovedUnstamped = false;
			if (findRoots || state.Motions.empty())
				state.FindSlots.clear();
			if (!findRoots && state.Motions.empty())
				return;
			// While the roots stay, a slot's place below its root changes only with the transforms, joint places and sprites
			// on the way up to it, or with what Attachments moved without a tick (SetMovedUnstamped): those changed since
			// the last Sync are visited, not every slot.
			if (!findRoots && PlaceChanged(since, unstamped))
				return;
			PlaceAll(since, findRoots, workers);
		}

	private:
		static constexpr std::uint32_t PlacementRun = 256;

		using Changes = RenderWorld::State::PlacementChanges;

		// The first of the kept lists of changes, emptied, so a steady scene allocates nothing.
		Changes& FirstChanges()
		{
			auto& scratch = m_State.ChangeScratch;
			if (scratch.empty())
				scratch.emplace_back();
			Empty(scratch.front());
			return scratch.front();
		}

		static void Empty(Changes& changes) noexcept
		{
			changes.Placed.clear();
			changes.Released.clear();
			changes.Failed = false;
		}

		// One slot's placement, its root found again or not; forced when its own inputs are known to have changed.
		void VisitPlacement(std::uint32_t slot, bool find, bool forced, std::uint32_t since, Changes& changes)
		{
			auto& state = m_State;
			const auto entity = state.Entities[slot];
			auto& placement = state.Placements[slot];
			const bool sprite = state.Sources[slot].Sprite;
			auto joint = find ? HeldOf(entity) : placement.Joint;
			auto motion = placement.Motion;
			if (find)
			{
				motion = GpuObjectPlacement::NoMotion;
				if (joint != RenderWorld::State::NoSlot)
				{
					const auto* node = m_Scene.FindNode(entity);
					const auto parent = node ? IndexOf(node->Parent) : RenderWorld::State::NoSlot;
					if (parent < state.MotionOfIndex.size() && state.MotionOfIndex[parent] != RenderWorld::State::NoSlot &&
						state.MotionEntities[state.MotionOfIndex[parent]] == node->Parent)
						motion = state.MotionOfIndex[parent];
					else
						joint = RenderWorld::State::NoSlot;
				}
				if (motion == GpuObjectPlacement::NoMotion)
					motion = FindMotion(entity);
			}
			const bool moved = motion != placement.Motion || joint != placement.Joint;
			if (motion == GpuObjectPlacement::NoMotion)
			{
				if (moved)
				{
					placement = {};
					placement.Flags = sprite ? GpuPlacementSprite : 0u;
					changes.Released.push_back(slot);
				}
				return;
			}
			// What is held at a joint moves with its own transform; the rest with its world.
			const auto local = m_Transforms.Find(entity);
			const auto world = m_Worlds.Find(entity);
			const auto spriteAt = sprite ? m_Sprites.Find(entity) : Pool::NoIndex;
			const bool changed = joint != RenderWorld::State::NoSlot ?
				local != Pool::NoIndex && m_Transforms.Ticks[local] > since :
				world != Pool::NoIndex && m_Worlds.Ticks[world] > since;
			if (!forced && !moved && !changed && !(spriteAt != Pool::NoIndex && m_Sprites.Ticks[spriteAt] > since))
				return;
			Mat4 offset = Mat4::Identity();
			if (joint != RenderWorld::State::NoSlot)
			{
				if (local != Pool::NoIndex)
					offset = Scene::ComposeLocal(offset, m_Transforms.At<const ECS::TransformComponent>(local));
			}
			else if (!ComposeBelow(entity, state.MotionEntities[motion], offset))
				return;
			if (spriteAt != Pool::NoIndex)
				offset = offset * SpriteLocal(m_Sprites.At<const ECS::SpriteComponent>(spriteAt));
			GpuObjectPlacement next;
			next.OffsetRows = RowsOf(offset);
			next.Motion = motion;
			next.Flags = sprite ? GpuPlacementSprite : 0u;
			next.Joint = joint;
			if (!SameRecord(next, placement))
			{
				placement = next;
				changes.Placed.push_back(slot);
			}
		}

		void ApplyPlacements(const Changes& changes)
		{
			auto& state = m_State;
			if (changes.Failed)
				throw std::bad_alloc();
			for (const auto slot : changes.Placed)
				state.MarkPlacementDirty(slot);
			// Its rows were drawn from the placement until now; the record's own go back.
			for (const auto slot : changes.Released)
			{
				state.MarkPlacementDirty(slot);
				state.MarkDirty(slot);
			}
		}

		// The listed slots with their roots found again, and those whose inputs changed since the given tick; false when
		// every slot is to be checked instead.
		bool PlaceChanged(std::uint32_t since, bool unstamped)
		{
			auto& state = m_State;
			const auto count = static_cast<std::uint32_t>(state.Objects.size());
			auto& changes = FirstChanges();
			for (const auto slot : state.FindSlots)
				if (slot < count)
					VisitPlacement(slot, true, true, since, changes);
			state.FindSlots.clear();
			const bool visited = !unstamped &&
				VisitChanged(since, [&](std::uint32_t slot) { VisitPlacement(slot, false, true, since, changes); });
			ApplyPlacements(changes);
			return visited;
		}

		// Every slot, its root found again or not, on the workers in runs.
		void PlaceAll(std::uint32_t since, bool find, JobSystem* workers)
		{
			auto& state = m_State;
			const auto count = static_cast<std::uint32_t>(state.Objects.size());
			const auto run = [&](std::uint32_t first, std::uint32_t last, Changes& changes) noexcept
			{
				try
				{
					for (auto slot = first; slot < last; ++slot)
						VisitPlacement(slot, find, false, since, changes);
				}
				catch (...)
				{
					changes.Failed = true;
				}
			};
			const auto parts = (count + PlacementRun - 1) / PlacementRun;
			if (!workers || parts <= 1)
			{
				auto& changes = FirstChanges();
				run(0, count, changes);
				ApplyPlacements(changes);
				return;
			}
			state.ChangeScratch.resize(parts);
			workers->ParallelFor(parts, [&](std::uint32_t part) noexcept
			{
				auto& changes = state.ChangeScratch[part];
				Empty(changes);
				const auto first = part * PlacementRun;
				run(first, std::min(first + PlacementRun, count), changes);
			});
			for (std::uint32_t part = 0; part < parts; ++part)
				ApplyPlacements(state.ChangeScratch[part]);
		}


		// Lists the slots of the entity and of everything below it, to have their roots found again.
		void FindBelow(Entity entity)
		{
			auto& state = m_State;
			if (!m_Scene.FindNode(entity))
				return;
			auto& walk = state.FindWalk;
			walk.assign(1, IndexOf(entity));
			while (!walk.empty())
			{
				const auto index = walk.back();
				walk.pop_back();
				FindIndex(index);
				for (auto child = m_Scene.m_Nodes[index].FirstChild; child != Scene::NoNode; child = m_Scene.m_Nodes[child].NextSibling)
					walk.push_back(child);
			}
		}

		void FindIndex(std::uint32_t index)
		{
			auto& state = m_State;
			for (const auto* slots : { &state.SlotOfIndex, &state.SpriteSlotOfIndex })
				if (index < slots->size() && (*slots)[index] != RenderWorld::State::NoSlot)
					state.FindSlots.push_back((*slots)[index]);
		}

		// Calls visit with each slot whose place below its root may have changed since the given tick, from the transforms,
		// joint places and sprites changed since. False when one changed above other entities without being their root:
		// every slot is checked then, and what was visited so far stays valid.
		template<typename Visit>
		bool VisitChanged(std::uint32_t since, Visit&& visit)
		{
			auto& state = m_State;
			const auto slotOf = [&](const std::vector<std::uint32_t>& slots, std::uint32_t index)
			{
				return index < slots.size() ? slots[index] : RenderWorld::State::NoSlot;
			};
			const auto moving = [&](Entity entity, std::uint32_t index)
			{
				const auto motion = slotOf(state.MotionOfIndex, index);
				return motion != RenderWorld::State::NoSlot && state.MotionEntities[motion] == entity;
			};
			// What a held slot (one drawn at a joint) is placed with is its own transform alone.
			const auto held = [&](std::uint32_t slot)
			{
				return slot != RenderWorld::State::NoSlot && state.Placements[slot].Joint != RenderWorld::State::NoSlot;
			};
			const auto above = [&](Entity entity)
			{
				const auto* node = m_Scene.FindNode(entity);
				return node && node->FirstChild != Scene::NoNode;
			};
			// A root's own transform moves what is below it, not their places below it; a root held at a joint is
			// placed with its own transform, as anything held is.
			for (std::size_t dense = 0; dense < m_Transforms.Count; ++dense)
				if (m_Transforms.Ticks[dense] > since)
				{
					const auto entity = m_Transforms.Entities[dense];
					const auto index = IndexOf(entity);
					const bool root = moving(entity, index);
					if (!root && above(entity))
						return false;
					for (const auto slot : { slotOf(state.SlotOfIndex, index), slotOf(state.SpriteSlotOfIndex, index) })
						if (slot != RenderWorld::State::NoSlot && (!root || held(slot)))
							visit(slot);
				}
			for (std::size_t dense = 0; dense < m_Places.Count; ++dense)
				if (m_Places.Ticks[dense] > since)
				{
					const auto entity = m_Places.Entities[dense];
					const auto index = IndexOf(entity);
					if (moving(entity, index))
						continue;
					if (above(entity))
						return false;
					for (const auto slot : { slotOf(state.SlotOfIndex, index), slotOf(state.SpriteSlotOfIndex, index) })
						if (slot != RenderWorld::State::NoSlot && !held(slot))
							visit(slot);
				}
			for (std::size_t dense = 0; dense < m_Sprites.Count; ++dense)
				if (m_Sprites.Ticks[dense] > since)
					if (const auto slot = slotOf(state.SpriteSlotOfIndex, IndexOf(m_Sprites.Entities[dense]));
						slot != RenderWorld::State::NoSlot)
						visit(slot);
			return true;
		}

		RenderWorld::State& m_State;
		const Scene& m_Scene;
		ECS::Registry& m_Registry;
		const RenderWorld::AssetResolver& m_Resolve;
		const RenderWorld::ShaderResolver& m_ResolveShader;
		const RenderWorld::MeshResolver& m_ResolveMesh;
		const Pool m_Meshes;
		const Pool m_Worlds;
		const Pool m_Materials;
		const Pool m_Sprites;
		const Pool m_Outlines;
		const Pool m_Transforms;
		const Pool m_Places;
		const std::uint32_t* m_Owners;
	};

	RenderWorld::RenderWorld()
		: m_State(std::make_unique<State>())
	{
		m_State->Generation = NextGeneration();
	}

	RenderWorld::~RenderWorld()
	{
		Clear();
	}

	void RenderWorld::Clear() noexcept
	{
		auto& state = *m_State;
		if (state.Registry)
			for (const auto subscription : state.Subscriptions)
				state.Registry->UnsubscribeLifecycle(subscription);
		auto marks = std::move(state.EditorMarks);
		const auto outline = state.SelectionOutline;
		// What SetMotion, SetHeld and SetMovedUnstamped gave is for the next Sync, which may begin with a Clear.
		const auto* moving = state.Moving;
		const float alpha = state.Alpha;
		const auto heldEntities = state.HeldEntities;
		const auto heldInput = state.HeldInput;
		const auto heldRevision = state.HeldRevision;
		const bool movedUnstamped = state.MovedUnstamped;
		state = State{};
		state.EditorMarks = std::move(marks);
		state.SelectionOutline = outline;
		state.Moving = moving;
		state.Alpha = alpha;
		state.HeldEntities = heldEntities;
		state.HeldInput = heldInput;
		state.HeldRevision = heldRevision;
		state.MovedUnstamped = movedUnstamped;
		state.Generation = NextGeneration();
	}

	void RenderWorld::SetEditorMarks(std::span<const ECS::Entity> selected, std::span<const ECS::Entity> hidden,
		const ECS::OutlineComponent& outline)
	{
		auto& state = *m_State;
		std::unordered_map<std::uint32_t, State::EditorMark> marks;
		const auto mark = [&](std::span<const ECS::Entity> entities, std::uint8_t flag)
		{
			for (const auto entity : entities)
			{
				auto& entry = marks[IndexOf(entity)];
				// A stale entity on a reused index gives way to the live one named alongside it.
				if (!(entry.Entity == entity))
					entry = { entity, 0 };
				entry.Flags |= flag;
			}
		};
		mark(selected, State::MarkSelected);
		mark(hidden, State::MarkHidden);
		const auto word = PackOutline(outline);
		const bool restyled = word != state.SelectionOutline;
		state.SelectionOutline = word;
		// Every entity that gained, lost or changed a mark is written again; with a new outline, every selected one.
		for (const auto& [index, entry] : state.EditorMarks)
		{
			const auto found = marks.find(index);
			if (found == marks.end() || !(found->second.Entity == entry.Entity) || found->second.Flags != entry.Flags ||
				(restyled && (entry.Flags & State::MarkSelected) != 0))
				state.Remarked.push_back(entry.Entity);
		}
		for (const auto& [index, entry] : marks)
		{
			const auto found = state.EditorMarks.find(index);
			if (found == state.EditorMarks.end() || !(found->second.Entity == entry.Entity))
				state.Remarked.push_back(entry.Entity);
		}
		state.EditorMarks = std::move(marks);
	}

	std::size_t RenderWorld::GetObjectCount() const noexcept
	{
		return m_State->Objects.size();
	}

	std::size_t RenderWorld::GetSpriteCount() const noexcept
	{
		return m_State->SpriteCount;
	}

	void RenderWorld::SetMotion(const TransformInterpolator* moving, float alpha) noexcept
	{
		m_State->Moving = moving;
		m_State->Alpha = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
	}

	void RenderWorld::SetHeld(std::span<const ECS::Entity> entities, std::span<const Mat4> joints, std::uint64_t revision)
		noexcept
	{
		m_State->HeldEntities = entities;
		m_State->HeldInput = joints;
		m_State->HeldRevision = revision;
	}

	void RenderWorld::SetMovedUnstamped() noexcept
	{
		m_State->MovedUnstamped = true;
	}

	Mat4 RenderWorld::GetDrawnDelta(const Scene& scene, ECS::Entity entity) const noexcept
	{
		const auto& state = *m_State;
		for (auto at = entity; !at.IsNull();)
		{
			const auto index = IndexOf(at);
			if (index < state.MotionOfIndex.size() && state.MotionOfIndex[index] != State::NoSlot &&
				state.MotionEntities[state.MotionOfIndex[index]] == at)
			{
				const auto& motion = state.Motions[state.MotionOfIndex[index]];
				const Mat4 to = MatrixOf(motion.ToRows);
				Mat4 inverse;
				if (!TryInverseAffine(to, inverse))
					return Mat4::Identity();
				return BlendPlaces(MatrixOf(motion.FromRows), to, state.Alpha) * inverse;
			}
			const auto* node = scene.FindNode(at);
			if (!node)
				break;
			at = node->Parent;
		}
		return Mat4::Identity();
	}

	void RenderWorld::Sync(Scene& scene, const AssetResolver& resolveAsset, const MeshResolver& resolveMesh,
		const ShaderResolver& resolveShader, MeshHandle spriteMesh, JobSystem* workers)
	{
		try
		{
			SyncUnchecked(scene, resolveAsset, resolveMesh, resolveShader, spriteMesh, workers);
		}
		catch (...)
		{
			// A partly applied sync leaves slots, groups or counts inconsistent. Forgetting the
			// scene makes the next Sync rebuild from the components (docs/DataModelDesign.md, FD-06).
			Clear();
			throw;
		}
	}

	void RenderWorld::SyncUnchecked(Scene& scene, const AssetResolver& resolveAsset, const MeshResolver& resolveMesh,
		const ShaderResolver& resolveShader, MeshHandle spriteMesh, JobSystem* workers)
	{
		auto& state = *m_State;
		auto& registry = scene.m_Registry;
		bool rebuild = false;
		if (state.Source != &scene || state.Registry != &registry || state.SceneId != scene.m_SceneId)
		{
			// This frame's skins were written for the new scene.
			auto skins = std::move(state.Skins);
			Clear();
			state.Skins = std::move(skins);
			state.Source = &scene;
			state.Registry = &registry;
			state.SceneId = scene.m_SceneId;
			state.Subscriptions = {
				registry.SubscribeLifecycle<ECS::StaticMeshComponent>(),
				registry.SubscribeLifecycle<ECS::WorldTransformComponent>(),
				registry.SubscribeLifecycle<ECS::MaterialComponent>(),
				registry.SubscribeLifecycle<ECS::SpriteComponent>(),
				registry.SubscribeLifecycle<ECS::OutlineComponent>() };
			rebuild = true;
		}
		// Every sprite's group names the quad, so a different one rebuilds.
		if (!(state.SpriteMesh == spriteMesh))
		{
			state.SpriteMesh = spriteMesh;
			rebuild = true;
		}
		// Batches from different subscriptions stay valid together: each read trims only its own type.
		std::array<ECS::LifecycleBatch, std::tuple_size_v<decltype(state.Subscriptions)>> batches{};
		for (std::size_t index = 0; index < batches.size(); ++index)
		{
			batches[index] = registry.ReadLifecycle(state.Subscriptions[index]);
			rebuild = rebuild || batches[index].Resync;
		}
		const auto since = state.Since;
		state.Since = registry.AdvanceChangeTick();

		RenderWorldSync sync(state, scene, registry, resolveAsset, resolveMesh, resolveShader);
		sync.MapSkins();
		if (rebuild)
		{
			state.Remarked.clear();
			sync.Rebuild();
			sync.UpdatePlacements(since, workers);
			return;
		}
		// Entities whose editor marks changed; one whose components also changed is written twice, which is harmless.
		for (const auto entity : state.Remarked)
			if (registry.IsAlive(entity))
				sync.Reconcile(entity);
		state.Remarked.clear();
		for (const auto& batch : batches)
			for (const auto& entry : batch.Entries)
				sync.Reconcile(entry.Target);
		sync.ApplyTicks(since, workers);
		if (!state.PendingMeshes.empty())
			sync.RetryPendingMeshes();
		sync.RegroupSkins();
		sync.RefreshMaterials();
		sync.UpdatePlacements(since, workers);
	}
}
