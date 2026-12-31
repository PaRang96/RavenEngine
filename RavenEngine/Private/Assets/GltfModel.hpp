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
	// glTF 2.0 models (.gltf with external or embedded buffers, .glb) through cgltf (docs/VisualQualityDesign.md,
	// V-E), in the engine's axes: glTF's +Y up and +Z forward become +Z up and +Y forward, and its +X (the
	// model's left) becomes -X. Parts follow FBX's rules (FD-23): a node with a mesh of one primitive is a
	// part; a mesh of several primitives makes its node a group with one part per primitive, named
	// "<node path>/Primitive<n>", so each part has one material. Draco- and meshopt-compressed meshes are not
	// supported.
	ModelMesh DecodeGltfMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part = {});
	std::vector<ModelFileNode> ReadGltfNodes(std::span<const std::byte> bytes, const std::filesystem::path& path);
	std::vector<std::string> ListGltfParts(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// The external buffer files the model reads, as cgltf finds them: each URI that is neither data nor a URL, decoded
	// and joined to the model's folder.
	std::vector<std::filesystem::path> ListGltfBuffers(std::span<const std::byte> bytes, const std::filesystem::path& path);

	// Skeletons and clips (docs/SkeletalAnimationDesign.md, A1): the joints are every skin's joints with their
	// ancestors; clips are the file's animations, with LINEAR, STEP and CUBICSPLINE samplers. Morph-target weights
	// are not read.
	ModelSkeleton ReadGltfSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path);
	std::vector<std::string> ListGltfClips(std::span<const std::byte> bytes, const std::filesystem::path& path);
	ModelClip DecodeGltfClip(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view name);

	// A glTF material as a Raven material file (MaterialFile.hpp), with the images it samples.
	struct GltfMaterial
	{
		std::string Name;
		// The material file's text without its id line, which the importer adds.
		std::string Text;
	};

	// An image the model samples: a file beside the model, or bytes embedded in it that the importer writes out.
	struct GltfImage
	{
		// The file the image is or will be, relative to the model's folder.
		std::filesystem::path File;
		// Embedded bytes; empty for a file the model references.
		std::vector<std::byte> Embedded;
		// Sampled as a base color or emissive map, so stored as sRGB.
		bool Srgb = false;
	};

	struct GltfMaterials
	{
		std::vector<GltfImage> Images;
		// Per glTF material, in file order. Texture lines name images as "{image <index>}", which the
		// importer replaces with the image's asset ID.
		std::vector<GltfMaterial> Materials;
	};

	// The model's materials and images. Embedded images get files under "<model stem>.images/".
	GltfMaterials ReadGltfMaterials(std::span<const std::byte> bytes, const std::filesystem::path& path);
}
