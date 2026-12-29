#pragma once

#include "Raven/Renderer/RenderWorld.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Renderer/MeshHandle.hpp"
#include "Raven/Math/Transform.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Renderer/SkinFrame.hpp"

#include <array>
#include <compare>
#include <map>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Raven
{
	namespace ECS
	{
		class Registry;
	}
	class TransformInterpolator;

	// GPU record of one object slot (docs/GpuDrivenDesign.md, G2). Shaders/GpuScene.hlsli mirrors it.
	struct GpuObjectData
	{
		// Rows of the 3x4 local-to-world matrix; a sprite's include its size and pivot.
		std::array<Vec4, 3> WorldRows;
		// Columns of the normal matrix. Sprites are unlit: the first carries the texture rectangle (u, v,
		// width, height) instead (docs/RenderingContentDesign.md, B0 contract 4).
		std::array<Vec4, 3> NormalToWorld;
		Vec4 Tint;
		// Index into the per-mesh draw groups and their mesh table entries.
		std::uint32_t Group = 0;
		std::uint32_t Material = 0;
		// RAVEN_OBJECT_* bits (Shaders/Raven/Limits.hlsli): hidden, non-finite, no shadow, shadow only, skinned,
		// no bounce.
		std::uint32_t Flags = 0;
		// The object's outline (docs/VisualQualityDesign.md, V8), 0 for none: the display color's sRGB bytes in bits
		// 0-23, and RAVEN_OUTLINE_* fields in bits 24-31 (Shaders/Raven/Limits.hlsli).
		std::uint32_t Outline = 0;
	};

	static_assert(std::is_trivially_copyable_v<GpuObjectData>);
	static_assert(sizeof(GpuObjectData) == 128);
	static_assert(offsetof(GpuObjectData, Group) == 112);

	// Where an object is drawn while an entity at or above it moves between two steps (docs/CrowdsDesign.md,
	// section 18): Place.comp.hlsl writes its record's rows as that entity's motion, blended by the frame, times the
	// offset rows. Shaders/GpuScene.hlsli mirrors it.
	struct GpuObjectPlacement
	{
		static constexpr std::uint32_t NoMotion = 0xffffffffu;
		// The object's rows relative to the moving entity: the transforms and joint places between them, and a sprite's
		// size and pivot.
		std::array<Vec4, 3> OffsetRows{ Vec4{ 1, 0, 0, 0 }, Vec4{ 0, 1, 0, 0 }, Vec4{ 0, 0, 1, 0 } };
		// The motion it follows, or NoMotion: the record's rows are then drawn as they are.
		std::uint32_t Motion = NoMotion;
		// RAVEN_PLACEMENT_* bits (Shaders/Raven/Limits.hlsli): a sprite keeps its texture rectangle in place of the
		// normal matrix.
		std::uint32_t Flags = 0;
		// The held joint (RenderWorld::SetHeld) between the motion and the offset, or NoMotion for none.
		std::uint32_t Joint = NoMotion;
		std::uint32_t Padding = 0;
	};

	static_assert(std::is_trivially_copyable_v<GpuObjectPlacement>);
	static_assert(sizeof(GpuObjectPlacement) == 64);
	static_assert(offsetof(GpuObjectPlacement, Motion) == 48 && offsetof(GpuObjectPlacement, Joint) == 56);
	inline constexpr std::uint32_t GpuPlacementSprite = 1;

	// One moving entity's world at the start and the end of the latest step. Shaders/GpuScene.hlsli mirrors it.
	struct GpuMotion
	{
		std::array<Vec4, 3> FromRows{};
		std::array<Vec4, 3> ToRows{};
	};

	static_assert(std::is_trivially_copyable_v<GpuMotion>);
	static_assert(sizeof(GpuMotion) == 96);

	// GPU record of one material (docs/RenderingContentDesign.md, B0 contract 1). Shaders/GpuScene.hlsli
	// mirrors it.
	struct GpuMaterialData
	{
		Vec4 BaseColor;
		// Elements of the bindless texture array (G4); slot 0 is the base color, element 0 is white.
		std::array<std::uint32_t, 4> Textures{};
		// The sampler of each texture slot (docs/RenderingContentDesign.md, B3).
		std::array<std::uint32_t, 4> Samplers{};
		// RAVEN_MATERIAL_* bits (Shaders/Raven/Limits.hlsli): lit, and cut out below AlphaCutoff.
		std::uint32_t Flags = 0;
		// The material shader's parameter values (B0 contract 1), in the values buffer.
		std::uint32_t ValueOffset = 0;
		std::uint32_t ValueCount = 0;
		float AlphaCutoff = 0.0f;
		// The physically based surface (docs/VisualQualityDesign.md, T6): metallic, perceptual roughness,
		// normal-map scale and occlusion strength. Textures 1 to 3 are the normal map, the packed
		// occlusion-roughness-metallic map and the emissive map; element 0 means none.
		Vec4 Surface{ 0.0f, 0.5f, 1.0f, 1.0f };
		// Linear emissive color in RGB and its luminance in cd/m² in W.
		Vec4 Emissive{ 1.0f, 1.0f, 1.0f, 0.0f };
		// Texture coordinates become uv * XY + ZW.
		Vec4 UvTransform{ 1.0f, 1.0f, 0.0f, 0.0f };
	};

	static_assert(std::is_trivially_copyable_v<GpuMaterialData>);
	static_assert(sizeof(GpuMaterialData) == 112);
	static_assert(offsetof(GpuMaterialData, Flags) == 48);
	static_assert(offsetof(GpuMaterialData, Surface) == 64);

	inline constexpr std::uint32_t GpuMaterialLit = 1;
	// Drawn by the cut-out pipeline (docs/VisualQualityDesign.md, V2).
	inline constexpr std::uint32_t GpuMaterialCutout = 2;

	// Bit 0 hides the object (culling skips it); bit 1 records that its Tint or inline material
	// values are not finite, which also hides it.
	inline constexpr std::uint32_t GpuObjectHidden = 1;
	inline constexpr std::uint32_t GpuObjectNonFinite = 2;
	// Bit 2 keeps the object out of shadow views, bit 3 out of the camera's (StaticMeshComponent::Shadows, V6b);
	// placement keeps them.
	inline constexpr std::uint32_t GpuObjectNoShadow = 4;
	inline constexpr std::uint32_t GpuObjectShadowOnly = 8;
	inline constexpr std::uint32_t GpuObjectShadowBits = GpuObjectNoShadow | GpuObjectShadowOnly;
	// Bit 4, which the shaders do not read: the editor hides the object (docs/EditorDesign.md, section 3.5), so it also
	// carries bit 0; placement keeps it.
	inline constexpr std::uint32_t GpuObjectEditorHidden = 16;
	// Bit 5: the object draws vertices skinned this frame, which moved by themselves too, so its motion vectors read
	// where they were (docs/SkeletalAnimationDesign.md, T6); placement keeps it.
	inline constexpr std::uint32_t GpuObjectSkinned = 32;
	// Bit 6 keeps the object out of GI's voxel copy (StaticMeshComponent::Bounce, docs/CrowdsDesign.md, CR4); placement
	// keeps it.
	inline constexpr std::uint32_t GpuObjectNoBounce = 64;
	// The shaders read the same bits (Raven/Limits.hlsli).
	static_assert(GpuMaterialLit == RAVEN_MATERIAL_LIT && GpuMaterialCutout == RAVEN_MATERIAL_CUTOUT &&
		GpuObjectHidden == RAVEN_OBJECT_HIDDEN && GpuObjectNonFinite == RAVEN_OBJECT_NON_FINITE &&
		GpuObjectNoShadow == RAVEN_OBJECT_NO_SHADOW && GpuObjectShadowOnly == RAVEN_OBJECT_SHADOW_ONLY &&
		GpuObjectSkinned == RAVEN_OBJECT_SKINNED && GpuObjectNoBounce == RAVEN_OBJECT_NO_BOUNCE &&
		GpuPlacementSprite == RAVEN_PLACEMENT_SPRITE);

	// The key of a material without a file: the entity's inline MaterialComponent values. The color is
	// compared by its bits, so equal values share an entry.
	struct InlineMaterialKey
	{
		std::array<std::uint32_t, 4> Color{};
		AssetId Texture;
		bool Lit = false;

		auto operator<=>(const InlineMaterialKey&) const = default;
	};

	// One material table entry (B0 contract 6): a material file, or one set of inline values. It owns
	// the leases its record was built from, so a texture stays resident while the entry uses it.
	struct MaterialEntry
	{
		// The material file's ID; nil for inline values.
		AssetId Asset;
		InlineMaterialKey Inline;
		Vec4 InlineColor;
		AssetLease Lease;
		// The material file's four maps (base color, normal, ORM, emissive), then a material shader's named
		// textures in declaration order: at most four, which ShaderInterface checks (MaxMaterialTextures).
		static constexpr std::size_t MapLeases = 4;
		static constexpr std::size_t TextureLeases = MapLeases + 4;
		std::array<AssetLease, TextureLeases> Textures;
		// The texture leases' revisions the record was built from; a texture loaded in the background
		// arriving, or reloading, changes one (FD-22).
		std::array<std::uint64_t, TextureLeases> TextureRevisions{};
		// The material lease's revision the record was built from; a reload changes it.
		std::uint64_t Revision = 0;
		// The material shader and the revision its parameters were packed from (B0 contract 7).
		AssetLease ShaderLease;
		std::uint64_t ShaderRevision = 0;
		std::uint32_t ShaderKey = 0;
		// The parameter block in State::Values, in float4 units, aligned to its own size.
		std::uint32_t ValueOffset = 0;
		std::uint32_t ValueCount = 0;
		// Objects using the entry; the last one frees it.
		std::uint32_t Users = 0;
		bool Live = false;
	};

	// What an object is drawn as, and its blend class (B0 contract 4): meshes are opaque; sprites are
	// opaque, cut out, or blended back to front on the CPU path.
	inline constexpr std::uint8_t DrawKindMesh = 0;
	inline constexpr std::uint8_t DrawKindSprite = 1;
	inline constexpr std::uint8_t DrawBlendOpaque = 0;
	inline constexpr std::uint8_t DrawBlendCutout = 1;
	inline constexpr std::uint8_t DrawBlendAlpha = 2;

	// The pipeline an object draws with (docs/RenderingContentDesign.md, B0 contract 3): the
	// material shader, blend class, cull mode, vertex offset and kind. Blended groups get no indirect
	// command; their objects are sorted on the CPU every frame.
	struct DrawPipelineKey
	{
		std::uint32_t Shader = 0;
		std::uint8_t Blend = DrawBlendOpaque;
		std::uint8_t Cull = 0;
		std::uint8_t Offset = 0;
		std::uint8_t Kind = DrawKindMesh;

		auto operator<=>(const DrawPipelineKey&) const = default;
	};

	struct DrawGroupKey
	{
		DrawPipelineKey Pipeline;
		MeshHandle Mesh;
		// 0 for the groups that draw a mesh as it is stored. An object skinned for itself is alone in its group: its
		// entity's index + 1 (docs/SkeletalAnimationDesign.md, A3). The objects showing a shared skin are one group:
		// SharedSkinBit and its place in SkinFrame::Shared (docs/CrowdsDesign.md, CR3).
		static constexpr std::uint32_t SharedSkinBit = 0x80000000u;
		std::uint32_t Skin = 0;

		bool IsShared() const noexcept { return (Skin & SharedSkinBit) != 0; }
		std::uint32_t GetPlace() const noexcept { return Skin & ~SharedSkinBit; }

		bool operator==(const DrawGroupKey&) const = default;
	};

	struct DrawGroupKeyHash
	{
		std::size_t operator()(const DrawGroupKey& key) const noexcept
		{
			const auto pipeline = std::size_t{ key.Pipeline.Shader } << 32 ^ std::size_t{ key.Pipeline.Kind } << 24 ^
				std::size_t{ key.Pipeline.Blend } << 16 ^ std::size_t{ key.Pipeline.Cull } << 8 ^ key.Pipeline.Offset;
			return std::hash<MeshHandle>{}(key.Mesh) ^ (pipeline ^ std::size_t{ key.Skin } * 0xff51afd7ed558ccdull) *
				0x9e3779b97f4a7c15ull;
		}
	};

	// One draw group: the objects of one (pipeline, mesh, skin), drawn by one indirect command for each LOD.
	struct DrawGroup
	{
		DrawGroupKey Key;
		// Live objects; a retired group has none and sits on the free list. A shared skin's group stays without any while
		// the skin is kept: units pass through it many times a second, and their motion vectors name the group they left.
		std::uint32_t Count = 0;
		// How far its material's vertex offset may move a vertex, in metres; culling grows by it.
		float OffsetBound = 0.0f;
		bool Live = false;
	};

	// What one object slot mirrors (B0 contract 4): a static mesh, or a sprite with the keys its
	// blended sort uses.
	struct ObjectSource
	{
		std::int32_t SortLayer = 0;
		std::int32_t SortOrder = 0;
		// Order of first appearance, breaking ties in the blended sort like the old submission order.
		std::uint32_t Sequence = 0;
		// The slot's position in State::Blended, or NoSlot.
		std::uint32_t Blended = 0xffffffffu;
		bool Sprite = false;
		// The mesh is loading in the background (FD-22); the slot is in State::PendingMeshes.
		bool MeshPending = false;
	};

	struct RenderWorld::State
	{
		static constexpr std::uint32_t NoSlot = 0xffffffffu;

		// The scene this world mirrors. A different scene or registry rebuilds the world.
		const Scene* Source = nullptr;
		ECS::Registry* Registry = nullptr;
		std::uint32_t SceneId = 0;
		// Lifecycle subscriptions: static mesh, world transform, material, sprite, outline.
		std::array<std::uint32_t, 5> Subscriptions{};
		// The change tick this world has consumed.
		std::uint32_t Since = 0;
		// Process-wide unique, renewed on every rebuild and clear; a renderer re-uploads
		// everything when the world's address or generation changes.
		std::uint64_t Generation = 0;

		// Dense object slots; removal moves the last slot into the gap.
		std::vector<GpuObjectData> Objects;
		std::vector<ECS::Entity> Entities;
		std::vector<ObjectSource> Sources;
		// Where each slot is drawn while something above it moves (docs/CrowdsDesign.md, section 18), parallel to Objects.
		std::vector<GpuObjectPlacement> Placements;
		std::vector<std::uint32_t> DirtyPlacements;
		std::vector<std::uint8_t> PlacementDirtyFlags;
		// The moving entities' two steps, in slots that stay put; a free slot has a null entity. Any change bumps the
		// revision, and the renderer then uploads them whole.
		std::vector<GpuMotion> Motions;
		std::vector<ECS::Entity> MotionEntities;
		std::vector<std::uint32_t> FreeMotions;
		// Per entity index, its motion slot or NoSlot.
		std::vector<std::uint32_t> MotionOfIndex;
		std::uint64_t MotionsRevision = 0;
		// What SetMotion gave: the entities that move between steps (null while nothing does), and how far the frame is
		// between the two.
		const TransformInterpolator* Moving = nullptr;
		std::uint64_t MovingRevision = ~0ull;
		// The interpolator's members the roots were found for.
		std::uint64_t MembersSeen = ~0ull;
		float Alpha = 1.0f;
		// What SetHeld gave, the revision the motions were found for, and per entity index its held position or NoSlot.
		// The joints are copied for the renderer on every Sync.
		std::span<const ECS::Entity> HeldEntities;
		std::span<const Mat4> HeldInput;
		std::uint64_t HeldRevision = 0;
		std::uint64_t HeldSeen = ~0ull;
		std::vector<std::uint32_t> HeldOfIndex;
		std::vector<std::uint32_t> HeldIndices;
		std::vector<Mat4> HeldJoints;
		// Per entity index, the interpolator entry the motions were last found with, or NoSlot; and the indices set.
		std::vector<std::uint32_t> EntryOfIndex;
		std::vector<std::uint32_t> EntryIndices;
		// Kept between Syncs, so a steady scene allocates nothing: the live motion slots, which motion slots were met, and
		// each worker run's placement changes.
		std::vector<std::uint32_t> RootScratch;
		std::vector<std::uint8_t> SeenScratch;
		struct PlacementChanges
		{
			std::vector<std::uint32_t> Placed;
			std::vector<std::uint32_t> Released;
			bool Failed = false;
		};
		std::vector<PlacementChanges> ChangeScratch;
		// Every slot's root is found again only after a rebuild, or when the scene no longer keeps who was linked elsewhere
		// since the last Sync (RelinkedSeen); otherwise only the slots listed here: new ones, those at or below a moving
		// entity that came, went or was linked elsewhere, and those held somewhere else. A slot may be listed twice.
		bool RootsStale = true;
		std::uint64_t RelinkedSeen = 0;
		std::vector<std::uint32_t> FindSlots;
		std::vector<std::uint32_t> FindWalk;
		// Each held entity's position before the held list changed, and which entities were held.
		std::vector<std::uint32_t> HeldBeforeOfIndex;
		std::vector<std::uint32_t> HeldBeforeIndices;
		// SetMovedUnstamped for this Sync, and whether it was set for the last one.
		bool MovedUnstamped = false;
		bool MovedUnstampedBefore = false;
		// Mesh slot and sprite slot per entity index, or NoSlot: an entity may have both.
		std::vector<std::uint32_t> SlotOfIndex;
		std::vector<std::uint32_t> SpriteSlotOfIndex;
		// The shared quad sprites draw on (B0 contract 4); a different one rebuilds the world.
		MeshHandle SpriteMesh;
		std::uint32_t SpriteCount = 0;
		// Objects whose record has an outline; the renderer skips the outline passes without any.
		std::uint32_t OutlineCount = 0;
		// Slots of blended sprites, in no order: the renderer sorts the visible ones back to front.
		std::vector<std::uint32_t> Blended;
		// Entities whose mesh is loading in the background; each Sync retries them until it arrives.
		std::vector<ECS::Entity> PendingMeshes;
		std::uint32_t NextSequence = 0;

		// Slots changed since a renderer last committed an upload. Entries past the object
		// count are stale and skipped.
		std::vector<std::uint32_t> Dirty;
		std::vector<std::uint8_t> DirtyFlags;

		// The material table: records and entries share slots, reused through the free list, and a
		// changed record uploads alone (B0 contract 6).
		std::vector<GpuMaterialData> Materials;
		std::vector<MaterialEntry> MaterialEntries;
		std::vector<std::uint32_t> FreeMaterials;
		std::map<AssetId, std::uint32_t> MaterialOfAsset;
		std::map<InlineMaterialKey, std::uint32_t> MaterialOfInline;
		std::vector<std::uint32_t> DirtyMaterials;
		std::vector<std::uint8_t> MaterialDirtyFlags;
		// Entities already reported for non-finite values, so each is logged once.
		std::vector<ECS::Entity> ReportedValues;
		// The editor's marks (docs/EditorDesign.md, section 3.5) by entity index, with the entity they were set for;
		// Clear keeps them. Remarked holds the entities whose marks changed, which the next Sync writes again.
		static constexpr std::uint8_t MarkSelected = 1;
		static constexpr std::uint8_t MarkHidden = 2;
		struct EditorMark
		{
			ECS::Entity Entity;
			std::uint8_t Flags = 0;
		};
		std::unordered_map<std::uint32_t, EditorMark> EditorMarks;
		std::vector<ECS::Entity> Remarked;
		std::uint32_t SelectionOutline = 0;
		// Every material's parameter block (B0 contract 7); any change bumps the revision, and the
		// renderer uploads them whole. Wasted counts the float4s left behind by moved blocks.
		std::vector<Vec4> Values;
		std::uint64_t ValuesRevision = 0;
		std::size_t WastedValues = 0;
		// Materials whose shader parameters were reported, by ID and revision, so each is logged once.
		std::vector<std::pair<AssetId, std::uint64_t>> ReportedMaterials;

		// Draw groups by (pipeline, mesh) (B0 contract 3). A group whose count reaches zero is
		// retired to the free list and reused for the next new key, so the IDs objects hold stay
		// stable.
		std::vector<DrawGroup> Groups;
		std::vector<std::uint32_t> FreeGroups;
		std::unordered_map<DrawGroupKey, std::uint32_t, DrawGroupKeyHash> GroupOfKey;
		// LayoutRevision changes when a group is added, retired or reused, which the GPU mesh table
		// and command order follow; CountRevision also changes with any group's count, which moves
		// the instance regions.
		std::uint64_t LayoutRevision = 0;
		std::uint64_t CountRevision = 0;
		// LayoutRevision's changes to groups that share a mesh. A character coming or going only adds or removes what
		// stands at its place, so GI's copies of the world do not start again for it (VulkanGpuScene::Changes).
		std::uint64_t SharedLayoutRevision = 0;
		// The mesh reference each slot resolved, parallel to Objects, so a Tint write never
		// re-resolves its mesh.
		std::vector<AssetRef<MeshAsset>> MeshRefs;

		// The frame's skinned meshes (docs/SkeletalAnimationDesign.md, A3), which SkinnedMeshes::Update writes before
		// Sync; Sync moves their objects into groups of their own and back.
		SkinFrame Skins;
		// Per entity index, its position in SkinnedEntities as of the last Sync, or NoSlot: Skins.Meshes first, then
		// Skins.Wearers.
		std::vector<std::uint32_t> SkinOfIndex;
		// The entities SkinOfIndex names, and those it named before; both kept so a steady scene allocates nothing.
		std::vector<ECS::Entity> SkinnedEntities;
		std::vector<ECS::Entity> SkinnedBefore;
		// Per entity index, 1 while a character carries its mesh without a skin (SkinWearer::NoSkin), as of the last Sync:
		// such an object keeps its group and flags from frame to frame, and RegroupSkins passes it by.
		std::vector<std::uint8_t> CarriedOfIndex;

		void MarkDirty(std::uint32_t slot)
		{
			if (slot >= DirtyFlags.size())
				DirtyFlags.resize(Objects.size(), 0);
			if (DirtyFlags[slot])
				return;
			Dirty.push_back(slot);
			DirtyFlags[slot] = 1;
		}

		void MarkPlacementDirty(std::uint32_t slot)
		{
			if (slot >= PlacementDirtyFlags.size())
				PlacementDirtyFlags.resize(Placements.size(), 0);
			if (PlacementDirtyFlags[slot])
				return;
			DirtyPlacements.push_back(slot);
			PlacementDirtyFlags[slot] = 1;
		}

		void MarkMaterialDirty(std::uint32_t slot)
		{
			if (slot >= MaterialDirtyFlags.size())
				MaterialDirtyFlags.resize(Materials.size(), 0);
			if (MaterialDirtyFlags[slot])
				return;
			DirtyMaterials.push_back(slot);
			MaterialDirtyFlags[slot] = 1;
		}

		// A renderer calls this once an upload containing every dirty slot was submitted.
		void CommitChanges() noexcept
		{
			for (const auto slot : Dirty)
				if (slot < DirtyFlags.size())
					DirtyFlags[slot] = 0;
			Dirty.clear();
			for (const auto slot : DirtyPlacements)
				if (slot < PlacementDirtyFlags.size())
					PlacementDirtyFlags[slot] = 0;
			DirtyPlacements.clear();
			for (const auto slot : DirtyMaterials)
				if (slot < MaterialDirtyFlags.size())
					MaterialDirtyFlags[slot] = 0;
			DirtyMaterials.clear();
		}
	};
}
