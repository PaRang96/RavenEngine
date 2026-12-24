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
	// With an empty part: every mesh of the file merged in model space, which is what the file's own ID
	// draws (one mesh, as before B7). With a part's name path: that node's mesh in its own space, which an
	// entity with the node's transform places. Throws when the part is not in the file.
	ModelMesh DecodeFbxMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part = {});
	// Every node on the way to a mesh, parents first, without reading geometry.
	std::vector<ModelFileNode> ReadFbxNodes(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// The name paths of the file's mesh nodes, in file order.
	std::vector<std::string> ListFbxParts(std::span<const std::byte> bytes, const std::filesystem::path& path);

	// Skeletons and clips (docs/SkeletalAnimationDesign.md, A1): the joints are every node a skin cluster binds or
	// the file marks as a bone (LimbNode, Root), with their ancestors; clips are the file's animation stacks.
	ModelSkeleton ReadFbxSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path);
	std::vector<std::string> ListFbxClips(std::span<const std::byte> bytes, const std::filesystem::path& path);
	ModelClip DecodeFbxClip(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view name);
}
