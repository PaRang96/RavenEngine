#pragma once

#include "Assets/ModelFile.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	std::vector<std::byte> ReadFbxBytes(const std::filesystem::path& path);
	// With an empty part: every mesh of the file merged in model space, which is what the file's own ID
	// draws (one mesh, as before B7). With a part's name path: that node's mesh in its own space, which an
	// entity with the node's transform places. Throws when the part is not in the file.
	ModelMesh DecodeFbxMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part = {});
	// Every node on the way to a mesh, parents first, without reading geometry.
	std::vector<ModelFileNode> ReadFbxNodes(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// The name paths of the file's mesh nodes, in file order.
	std::vector<std::string> ListFbxParts(std::span<const std::byte> bytes, const std::filesystem::path& path);
}
