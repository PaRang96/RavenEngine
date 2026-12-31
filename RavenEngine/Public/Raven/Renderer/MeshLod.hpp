#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace Raven
{
	// A model's LOD setting (docs/CrowdsDesign.md, CR2), the `lods` and `lod-file` lines of its sidecar. By default the
	// engine decides.
	struct LodSettings
	{
		// Always draw the full mesh.
		bool Off = false;
		// Where LOD1 to LOD4 begin: the share of the screen's height the mesh's longest side takes there, at high quality
		// and 1440 pixels of height. 0 where the engine decides.
		std::array<float, 4> Sizes{};
		// The files beside the model, in its format, that hold LOD1 to LOD4, named "<model>_LOD<n>" (docs/CrowdsDesign.md,
		// section 23); empty where there is none. A level without a file, or a file without one of the model's parts, leaves
		// that LOD out for it, as a node without a LOD version does.
		std::array<std::string, 4> Files{};

		bool operator==(const LodSettings&) const = default;
	};

	// A simpler version of a mesh (docs/CrowdsDesign.md, CR2): a triangle list over the mesh's own vertices.
	struct MeshLod
	{
		// Its indices, among the indices of all the mesh's LODs.
		std::uint32_t FirstIndex = 0;
		std::uint32_t IndexCount = 0;
		// It uses only the mesh's first vertices, this many.
		std::uint32_t VertexCount = 0;
		// About how far it strays from the full mesh, in the mesh's units; a view draws it where that is too small to see.
		float Error = 0.0f;
	};

	// A mesh's simpler LODs, each simpler than the one before, and their indices; borrowed.
	struct MeshLods
	{
		std::span<const MeshLod> Entries;
		std::span<const std::uint32_t> Indices;
	};
}
