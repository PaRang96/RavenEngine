#pragma once

#include "Assets/ModelFile.hpp"
#include "Raven/Core/Api.hpp"
#include "Renderer/SkinFrame.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	// What a loaded skinned mesh's vertices follow (docs/SkeletalAnimationDesign.md, A3).
	struct ModelSkin
	{
		std::vector<SkinJoint> Palette;
		// Per palette entry, the box of the stored vertices it weighs; a negative half extent when it weighs none. A
		// skinned vertex is a weighted mean of where its joints hold it, so it lies within these boxes moved by their
		// joints, whatever the pose: blends of clips, and later layers and IK, stay inside (T7).
		std::vector<MeshBounds> Reach;
		// The mesh's LODs, the full mesh first: how far each strays from it, and how many of its first vertices it uses.
		struct Lod
		{
			float Error = 0.0f;
			std::uint32_t VertexCount = 0;
		};
		std::vector<Lod> Lods;
	};

	// The skin of a decoded skinned mesh.
	RAVEN_API ModelSkin MakeModelSkin(const ModelMesh& mesh);

	// The skeleton's joint per palette entry.
	struct SkinBinding
	{
		std::vector<std::uint16_t> Targets;
	};

	// Matches the palette to the skeleton's joints by name path, so a mesh from another file fits a skeleton that has
	// its joints. Refuses, with the reason, a mesh that names a joint the skeleton lacks.
	RAVEN_API std::expected<SkinBinding, std::string> BindSkin(const ModelSkeleton& skeleton, const ModelSkin& skin);

	// Writes the palette's matrices for one pose and returns the box that holds the skinned vertices. `joints` are the
	// skeleton's joint-to-model matrices, and `modelToMesh` takes the character's space to the mesh entity's.
	RAVEN_API MeshBounds PoseSkin(const ModelSkin& skin, const SkinBinding& binding, std::span<const Mat4> joints,
		const Mat4& modelToMesh, std::span<SkinMatrix> matrices) noexcept;
}
