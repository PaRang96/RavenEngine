#pragma once

#include "Assets/DerivedData.hpp"
#include "Assets/ModelFile.hpp"

#include <filesystem>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace Raven
{
	class JobSystem;

	// A mesh as loading uses it: decoded, with its LOD files and LODs (docs/CrowdsDesign.md, sections 23 and 24).
	struct ImportedMesh
	{
		ModelMesh Mesh;
		// The key it is stored under.
		DerivedKey Key;
		// Its LOD files and every external buffer the model and its LOD files read, with the bytes read of each: the
		// asset's other watched inputs.
		std::vector<std::filesystem::path> Inputs;
		std::vector<std::vector<std::byte>> InputContents;
		// Read from the store rather than made.
		bool Stored = false;
	};

	// Imports a model's mesh, or its part: from the store when it holds the entry, otherwise decoded from `model` (the
	// bytes of the file at `path`) and its LOD files, given its LODs (BuildMeshLods, on the workers when given), and kept
	// in the store. Throws as the decoders do.
	RAVEN_API ImportedMesh ImportMesh(std::span<const std::byte> model, const std::filesystem::path& path,
		const std::string& part, const LodSettings& lods, const DerivedDataStore* store, JobSystem* workers = nullptr,
		std::stop_token stop = {});

	// A finished mesh as a store entry's bytes, and back; the reader throws for bytes it cannot take. File format; never
	// change without changing StoredMeshVersion.
	RAVEN_API std::vector<std::byte> EncodeStoredMesh(const ModelMesh& mesh);
	RAVEN_API ModelMesh DecodeStoredMesh(std::span<const std::byte> bytes);
}
