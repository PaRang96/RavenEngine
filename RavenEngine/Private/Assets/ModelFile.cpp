#include "Assets/ModelFile.hpp"

#include "Assets/AssetKinds.hpp"
#include "Assets/FbxMesh.hpp"
#include "Assets/GltfModel.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"

#include <stdexcept>

namespace Raven
{
	namespace
	{
		bool IsGltf(const std::filesystem::path& path)
		{
			const auto extension = LowercaseExtension(path);
			return extension == ".gltf" || extension == ".glb";
		}
	}

	std::vector<std::byte> ReadModelBytes(const std::filesystem::path& path)
	{
		return Files::ReadBinary(path, MaxModelFileBytes);
	}

	ModelMesh DecodeModelMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part)
	{
		return IsGltf(path) ? DecodeGltfMesh(bytes, path, part) : DecodeFbxMesh(bytes, path, part);
	}

	std::vector<ModelFileNode> ReadModelNodes(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ReadGltfNodes(bytes, path) : ReadFbxNodes(bytes, path);
	}

	std::vector<std::string> ListModelParts(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ListGltfParts(bytes, path) : ListFbxParts(bytes, path);
	}
}
