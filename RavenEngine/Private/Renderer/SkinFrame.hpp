#pragma once

#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/MeshHandle.hpp"
#include "Renderer/MeshBounds.hpp"

#include <array>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace Raven
{
	// Rows of a 3x4 matrix that moves a skinned mesh's stored vertices to where its joint holds them this frame, in the
	// mesh entity's own space, so the object record places skinned and static meshes alike. Skinning.comp.hlsl reads
	// the same 48 bytes.
	struct SkinMatrix
	{
		std::array<Vec4, 3> Rows;
	};

	static_assert(std::is_trivially_copyable_v<SkinMatrix> && sizeof(SkinMatrix) == 48);

	// One mesh a posed character wears this frame.
	struct SkinnedMesh
	{
		ECS::Entity Entity;
		MeshHandle Mesh;
		// Its palette's matrices in SkinFrame::Matrices.
		std::uint32_t FirstMatrix = 0;
		std::uint32_t MatrixCount = 0;
		// Holds every skinned vertex, in the mesh entity's space (docs/SkeletalAnimationDesign.md, T7).
		MeshBounds Bounds{};
		// Whether its shape differs from the last frame's, for the copies of the world the GPU keeps (GI).
		bool Moved = true;
	};

	// A skinned mesh in one pose that many characters show at once (docs/CrowdsDesign.md, CR3). It is skinned once and
	// kept, and the characters showing it are instances of one draw.
	struct SharedSkin
	{
		// Names what the place holds, and never comes back; 0 while the place is empty.
		std::uint64_t Id = 0;
		MeshHandle Mesh;
		// Its LODs from this one on are skinned: the mesh's first vertices, this many.
		std::uint32_t FirstLod = 0;
		std::uint32_t VertexCount = 0;
		// Its palette's matrices in SkinFrame::Matrices, only in the frames that ask for it to be skinned.
		std::uint32_t FirstMatrix = 0;
		std::uint32_t MatrixCount = 0;
		// Holds every skinned vertex, in the mesh entity's space.
		MeshBounds Bounds{};
		// The renderer holds it; without that the next frame brings its matrices again.
		bool Filled = false;
		// Its palette's matrices, kept for picking the characters that show it.
		std::vector<SkinMatrix> Pose;
	};

	// A mesh entity of a character that shows a shared skin this frame, by its place in SkinFrame::Shared, or one any
	// character carries, such as a shield, with NoSkin.
	struct SkinWearer
	{
		static constexpr std::uint32_t NoSkin = 0xffffffffu;
		ECS::Entity Entity;
		std::uint32_t Skin = NoSkin;
	};

	// The camera the last frame was drawn from, which decides how large a character is on screen.
	struct DrawnView
	{
		Vec3 Eye{};
		// Pixels one metre covers: at a distance of one metre in perspective, everywhere without it. 0 before any frame.
		float PixelsPerMetre = 0.0f;
		bool Perspective = true;
		// How far a simpler LOD may stray, in pixels (QualityTier::LodError).
		float LodError = 0.0f;
	};

	// The skinned meshes of one frame (docs/SkeletalAnimationDesign.md, A3): the animation runtime writes them into the
	// render world, and the renderer skins them once before anything draws.
	struct SkinFrame
	{
		// The meshes with a pose of their own.
		std::vector<SkinnedMesh> Meshes;
		std::vector<SkinMatrix> Matrices;
		// The shared skins, each at a place it keeps, and the meshes that show one or are carried.
		std::vector<SharedSkin> Shared;
		std::vector<SkinWearer> Wearers;
		// Never the same for two frames; 0 before the first.
		std::uint64_t Number = 0;
		// Written by the renderer.
		DrawnView View;
	};
}
