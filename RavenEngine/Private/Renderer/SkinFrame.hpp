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

	// The skinned meshes of one frame (docs/SkeletalAnimationDesign.md, A3): the animation runtime writes them into the
	// render world, and the renderer skins them once before anything draws.
	struct SkinFrame
	{
		std::vector<SkinnedMesh> Meshes;
		std::vector<SkinMatrix> Matrices;
	};
}
