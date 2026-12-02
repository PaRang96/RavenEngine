#pragma once

#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/ColorVertex.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	// What the model formats Raven imports (FBX through ufbx, glTF 2.0 through cgltf) decode to.
	struct ModelMesh
	{
		std::vector<ColorVertex> Vertices;
		std::vector<std::uint32_t> Indices;
	};

	// One node of a model file (docs/RenderingContentDesign.md, FD-23): its name path, its parent in
	// the list (parents come first, -1 for a top-level node), its transform relative to the parent in
	// the engine's axes and metres, and whether it holds a mesh, which makes it a part.
	struct ModelFileNode
	{
		std::string Path;
		std::string Name;
		std::int32_t Parent = -1;
		Vec3 Position{};
		Quat Rotation{};
		Vec3 Scale{ 1.0f, 1.0f, 1.0f };
		bool Mesh = false;
		// The part's material in the file (glTF), or -1: FBX parts take the entity's material.
		std::int32_t Material = -1;
	};


	// The limits every model format shares (owner decision Q1, 2026-12-02; docs/AssetSystem.md lists them for
	// designers). Shipped games decode models at load too (no content cook), so these bound players' memory.
	// Triangles per model file: the same 300k-triangle building loads as glTF and as FBX. A model at the limit
	// takes about 2.9 GB of corners (16M x 3 x 60 bytes) while it is welded.
	inline constexpr std::size_t MaxModelTriangles = 16 * 1024 * 1024;
	// The model file itself (.fbx, .gltf, .glb with its embedded buffers); a .gltf's external .bin buffers have
	// their own, larger limit (GltfModel.cpp).
	inline constexpr std::size_t MaxModelFileBytes = 64 * 1024 * 1024;

	// Every model format by extension (.fbx, .gltf, .glb): the same calls FbxMesh.hpp and GltfModel.hpp make
	// for one format.
	std::vector<std::byte> ReadModelBytes(const std::filesystem::path& path);
	ModelMesh DecodeModelMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part = {});
	std::vector<ModelFileNode> ReadModelNodes(std::span<const std::byte> bytes, const std::filesystem::path& path);
	std::vector<std::string> ListModelParts(std::span<const std::byte> bytes, const std::filesystem::path& path);
}
