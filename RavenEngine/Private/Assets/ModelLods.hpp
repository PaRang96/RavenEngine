#pragma once

#include "Assets/ModelFile.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	// The LODs an artist made (docs/CrowdsDesign.md, CR2), which every model format names alike: a node named like its full
	// mesh with "_LOD1", "_LOD2" and so on at the end is a simpler version of it, not a part of its own. The full mesh is
	// named with "_LOD0" or without an ending.

	struct LodName
	{
		std::string_view Base;
		std::uint32_t Lod = 0;
	};

	// "Body_LOD2" is LOD 2 of "Body", in capitals or not; nothing for a name without such an ending. Nodes and separate
	// LOD files are named alike.
	std::optional<LodName> SplitLodName(std::string_view name) noexcept;

	// One node of a model file, parents before their children, as LinkLods reads it.
	struct LodNode
	{
		std::string_view Name;
		std::int32_t Parent = -1;
		bool Mesh = false;
	};

	struct LodLink
	{
		// The node this one is a simpler version of; -1 for a node that draws as itself.
		std::int32_t Full = -1;
		// The number in its name, or its parent's; 0 without one.
		std::uint32_t Lod = 0;
	};

	// Which nodes are simpler versions of which. A LOD matches the full mesh whose name and parents' names are the same
	// without their endings, so whole groups may be repeated per LOD as well as single nodes. One without a full mesh is an
	// ordinary part, reported in `problems`; so is a number past LOD4.
	RAVEN_API std::vector<LodLink> LinkLods(std::span<const LodNode> nodes, std::vector<std::string>& problems);

	// One part of a decode with its versions, simplest last. Mesh is whatever the format reads a mesh from.
	template<typename Mesh>
	struct PartVersions
	{
		struct Version
		{
			std::uint32_t Lod = 0;
			Mesh Source{};
		};
		Mesh Full{};
		// By LOD number, which may skip some.
		std::vector<Version> Simpler;

		// What the part draws where the model draws `lod`: that version, or the simplest one before it.
		const Mesh& At(std::uint32_t lod) const noexcept
		{
			const Mesh* result = &Full;
			for (const auto& version : Simpler)
				if (version.Lod <= lod)
					result = &version.Source;
			return *result;
		}
	};

	// The LOD numbers any of the parts has, in order.
	template<typename Mesh>
	std::vector<std::uint32_t> LodNumbers(std::span<const PartVersions<Mesh>> parts)
	{
		std::vector<std::uint32_t> result;
		for (const auto& part : parts)
			for (const auto& version : part.Simpler)
				result.push_back(version.Lod);
		std::sort(result.begin(), result.end());
		result.erase(std::unique(result.begin(), result.end()), result.end());
		return result;
	}

	// Gives a welded mesh its LODs: `indices` holds every version's triangles, the full mesh's first, and `starts` where
	// each version begins. BuildMeshLods fills in the rest.
	void SplitLods(ModelMesh& mesh, std::span<const std::uint32_t> indices, std::span<const std::size_t> starts);

	// Gives a mesh its next simpler LOD from a separate file (docs/CrowdsDesign.md, section 22, layer 2): the version's
	// vertices follow the mesh's, and its skin names the mesh's palette entries, matched by joint name path and bind.
	// Throws, naming `path`, for a version with LODs of its own, or with a skin where the mesh has none or the other
	// way round. BuildMeshLods finishes it.
	RAVEN_API void AppendLodVersion(ModelMesh& mesh, const ModelMesh& version, const std::filesystem::path& path);
}
