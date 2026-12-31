#include "Assets/MeshImport.hpp"

#include "Assets/AssetKinds.hpp"
#include "Assets/GltfModel.hpp"
#include "Assets/MeshLods.hpp"
#include "Assets/ModelLods.hpp"
#include "Core/ImporterVersions.hpp"
#include "Core/ByteFormat.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"

#include <meshoptimizer.h>
#include <ufbx.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace Raven
{
	namespace
	{
		// The stored mesh's layout (EncodeStoredMesh). Bump it with any change to the bytes it writes.
		constexpr std::uint32_t StoredMeshVersion = 1;

		// Which part of a LOD file stands for a part of its model: a node by its name path, a merged material part by its
		// material's name (the files number their materials apart), the whole model as itself. Nothing where the file has
		// none, and that LOD is left out for the part, as a node without a LOD version is.
		std::optional<std::string> LodFilePart(const std::string& part, std::span<const std::byte> model,
			const std::filesystem::path& modelPath, std::span<const std::byte> file, const std::filesystem::path& filePath)
		{
			if (part.empty())
				return part;
			if (!part.starts_with('#'))
			{
				const auto parts = ListModelParts(file, filePath);
				return std::find(parts.begin(), parts.end(), part) != parts.end() ? std::optional(part) : std::nullopt;
			}
			// Merged material parts are glTF's: "#material/none" for meshes without one, "#material/<n>" otherwise.
			const auto materials = PartMaterials(ReadModelNodes(file, filePath));
			if (part == MergedPartPath(-1))
				return std::find(materials.begin(), materials.end(), -1) != materials.end() ? std::optional(part) : std::nullopt;
			const auto& own = ReadGltfMaterials(model, modelPath).Materials;
			const auto& theirs = ReadGltfMaterials(file, filePath).Materials;
			const auto index = part.substr(part.rfind('/') + 1);
			const auto material = static_cast<std::size_t>(std::stoul(index));
			if (material >= own.size())
				return std::nullopt;
			const auto named = [&](const GltfMaterial& entry) { return entry.Name == own[material].Name; };
			const auto found = std::find_if(theirs.begin(), theirs.end(), named);
			if (found == theirs.end())
				return std::nullopt;
			if (std::count_if(own.begin(), own.end(), named) > 1 || std::count_if(theirs.begin(), theirs.end(), named) > 1)
				throw std::runtime_error(PathToUtf8(filePath.filename()) + " and its model must name their materials apart: \"" +
					own[material].Name + "\" repeats");
			const auto mapped = static_cast<std::int32_t>(found - theirs.begin());
			return std::find(materials.begin(), materials.end(), mapped) != materials.end() ? std::optional(MergedPartPath(mapped))
				: std::nullopt;
		}

		struct InputFile
		{
			std::filesystem::path Path;
			std::vector<std::byte> Bytes;
		};

		// What a mesh is made from besides its model's bytes: its LOD files, in order (none when LODs are off), and the
		// buffers the model and each LOD file read.
		struct MeshInputs
		{
			std::vector<InputFile> LodFiles;
			std::vector<InputFile> Buffers;
		};

		void ReadBuffers(std::span<const std::byte> model, const std::filesystem::path& path, std::vector<InputFile>& buffers)
		{
			for (auto& buffer : ListModelBuffers(model, path))
			{
				auto bytes = Files::ReadBinary(buffer, MaxModelBufferBytes);
				buffers.push_back({ std::move(buffer), std::move(bytes) });
			}
		}

		MeshInputs ReadInputs(std::span<const std::byte> model, const std::filesystem::path& path, const LodSettings& lods)
		{
			MeshInputs inputs;
			ReadBuffers(model, path, inputs.Buffers);
			if (lods.Off)
				return inputs;
			for (const auto& file : lods.Files)
				if (!file.empty())
				{
					auto lodPath = path.parent_path() / PathFromUtf8(file);
					auto bytes = ReadModelBytes(lodPath);
					ReadBuffers(bytes, lodPath, inputs.Buffers);
					inputs.LodFiles.push_back({ std::move(lodPath), std::move(bytes) });
				}
			return inputs;
		}

		// A file the key names: its size and digest, after its place beside the model as the sidecar or the model names it
		// (never the name on disk, whose case a packaged copy may not keep). File format; never change.
		void KeyLine(std::ostream& text, std::string_view kind, std::span<const std::byte> bytes,
			const std::filesystem::path& file = {})
		{
			text << kind;
			if (!file.empty())
				text << ' ' << std::quoted(GenericPathToUtf8(file));
			text << ' ' << bytes.size() << ' ' << std::hex << StoredDigest(bytes) << std::dec << '\n';
		}

		// Everything a stored mesh is made from. File format; never change what a line says without changing a version
		// in it. MikkTSpace has no version mark: swapping it bumps ImporterVersion::Fbx, as does any change to what the mesh
		// decoders or BuildMeshLods make.
		DerivedKey MeshKey(std::span<const std::byte> model, const std::filesystem::path& path, const std::string& part,
			const LodSettings& lods, const MeshInputs& inputs)
		{
			std::ostringstream text;
			text.imbue(std::locale::classic());
			text << "raven-derived 1\nmesh " << StoredMeshVersion << "\nimporter " << ImporterVersion::Fbx << "\nmeshoptimizer "
				<< MESHOPTIMIZER_VERSION << "\nufbx " << UFBX_HEADER_VERSION << "\ncgltf " << RAVEN_CGLTF_VERSION_TEXT << "\nlayout " << sizeof(ColorVertex) << ' '
				<< sizeof(SkinVertex) << ' ' << sizeof(MeshLod) << "\nformat " << LowercaseExtension(path) << "\npart "
				<< std::quoted(part) << "\nlods " << (lods.Off ? "off" : "on");
			for (const float size : lods.Sizes)
				text << ' ' << std::format("{}", size);
			text << '\n';
			const auto folder = path.parent_path();
			KeyLine(text, "source", model);
			for (const auto& file : inputs.LodFiles)
				KeyLine(text, "lod-file", file.Bytes, file.Path.lexically_relative(folder));
			for (const auto& file : inputs.Buffers)
				KeyLine(text, "buffer", file.Bytes, file.Path.lexically_relative(folder));
			return { text.str() };
		}

		// A model's LOD files (docs/CrowdsDesign.md, section 23): the same part of each, in order, as its next simpler LODs.
		void AddLodFiles(ModelMesh& mesh, std::span<const std::byte> model, const std::filesystem::path& path,
			const std::string& part, std::span<const InputFile> files)
		{
			if (files.empty())
				return;
			if (!mesh.Lods.empty())
				throw std::runtime_error(PathToUtf8(path.filename()) + " has LODs in the file and in separate files; keep one "
					"kind");
			for (const auto& file : files)
				if (const auto lodPart = LodFilePart(part, model, path, file.Bytes, file.Path))
					AppendLodVersion(mesh, DecodeModelMesh(file.Bytes, file.Path, *lodPart), file.Path);
		}

		template <typename T>
		void AppendAll(std::vector<std::byte>& bytes, const std::vector<T>& values)
		{
			ByteFormat::Append(bytes, static_cast<std::uint64_t>(values.size()));
			const auto* data = reinterpret_cast<const std::byte*>(values.data());
			bytes.insert(bytes.end(), data, data + values.size() * sizeof(T));
		}

		template <typename T>
		T Get(std::span<const std::byte>& bytes)
		{
			T value{};
			if (!ByteFormat::Take(bytes, value))
				throw std::runtime_error("A stored mesh ends early");
			return value;
		}

		template <typename T>
		void GetAll(std::span<const std::byte>& bytes, std::vector<T>& values)
		{
			static_assert(std::is_trivially_copyable_v<T>);
			const auto count = Get<std::uint64_t>(bytes);
			if (count > bytes.size() / sizeof(T))
				throw std::runtime_error("A stored mesh ends early");
			values.resize(static_cast<std::size_t>(count));
			std::memcpy(values.data(), bytes.data(), values.size() * sizeof(T));
			bytes = bytes.subspan(values.size() * sizeof(T));
		}

		// Whether every buffer still holds what the key named, so a mesh made while one was being rewritten is not kept
		// under the old bytes' key.
		bool BuffersUnchanged(std::span<const InputFile> buffers) noexcept
		{
			try
			{
				return std::ranges::all_of(buffers, [](const InputFile& buffer)
					{ return Files::ReadBinary(buffer.Path, MaxModelBufferBytes) == buffer.Bytes; });
			}
			catch (...)
			{
				return false;
			}
		}
	}

	std::vector<std::byte> EncodeStoredMesh(const ModelMesh& mesh)
	{
		// File format; never change without changing StoredMeshVersion: each list's count, then its values as the engine
		// holds them, the palette's names after their lengths.
		std::vector<std::byte> bytes;
		bytes.reserve(mesh.Vertices.size() * sizeof(ColorVertex) + (mesh.Indices.size() + mesh.LodIndices.size()) * 4 +
			mesh.Skin.size() * sizeof(SkinVertex) + 1024);
		AppendAll(bytes, mesh.Vertices);
		AppendAll(bytes, mesh.Indices);
		AppendAll(bytes, mesh.Lods);
		AppendAll(bytes, mesh.LodIndices);
		AppendAll(bytes, mesh.Skin);
		ByteFormat::Append(bytes, static_cast<std::uint64_t>(mesh.Palette.size()));
		for (const auto& joint : mesh.Palette)
		{
			ByteFormat::Append(bytes, joint.Joint);
			ByteFormat::Append(bytes, joint.InverseBind);
			ByteFormat::Append(bytes, static_cast<std::uint32_t>(joint.Path.size()));
			const auto* text = reinterpret_cast<const std::byte*>(joint.Path.data());
			bytes.insert(bytes.end(), text, text + joint.Path.size());
		}
		return bytes;
	}

	ModelMesh DecodeStoredMesh(std::span<const std::byte> bytes)
	{
		ModelMesh mesh;
		GetAll(bytes, mesh.Vertices);
		GetAll(bytes, mesh.Indices);
		GetAll(bytes, mesh.Lods);
		GetAll(bytes, mesh.LodIndices);
		GetAll(bytes, mesh.Skin);
		const auto joints = Get<std::uint64_t>(bytes);
		if (joints > MaxSkinPalette)
			throw std::runtime_error("A stored mesh names too many joints");
		for (std::uint64_t index = 0; index < joints; ++index)
		{
			SkinJoint joint;
			joint.Joint = Get<std::uint32_t>(bytes);
			joint.InverseBind = Get<Mat4>(bytes);
			const auto length = Get<std::uint32_t>(bytes);
			if (length > bytes.size())
				throw std::runtime_error("A stored mesh ends early");
			joint.Path.assign(reinterpret_cast<const char*>(bytes.data()), length);
			bytes = bytes.subspan(length);
			mesh.Palette.push_back(std::move(joint));
		}
		// What the renderer trusts: every index names a vertex, every LOD lies within its indices, a skin per vertex.
		const auto vertices = mesh.Vertices.size();
		const auto inRange = [&](const std::vector<std::uint32_t>& indices)
		{
			return std::ranges::all_of(indices, [&](std::uint32_t index) { return index < vertices; });
		};
		const bool lodsFit = std::ranges::all_of(mesh.Lods, [&](const MeshLod& lod)
			{ return std::uint64_t{ lod.FirstIndex } + lod.IndexCount <= mesh.LodIndices.size() && lod.VertexCount <= vertices; });
		if (!bytes.empty() || !inRange(mesh.Indices) || !inRange(mesh.LodIndices) || !lodsFit ||
			(!mesh.Skin.empty() && mesh.Skin.size() != vertices))
			throw std::runtime_error("A stored mesh does not hold together");
		return mesh;
	}

	ImportedMesh ImportMesh(std::span<const std::byte> model, const std::filesystem::path& path, const std::string& part,
		const LodSettings& lods, const DerivedDataStore* store, JobSystem* workers, std::stop_token stop)
	{
		ImportedMesh result;
		auto inputs = ReadInputs(model, path, lods);
		result.Key = MeshKey(model, path, part, lods, inputs);
		std::optional<ModelMesh> stored;
		if (store)
			if (auto entry = store->Read(result.Key))
				try
				{
					stored = DecodeStoredMesh(*entry);
				}
				catch (const std::exception&)
				{
					// Made again below; the new entry replaces it.
				}
		if (stored)
		{
			result.Mesh = std::move(*stored);
			result.Stored = true;
		}
		else
		{
			result.Mesh = DecodeModelMesh(model, path, part);
			AddLodFiles(result.Mesh, model, path, part, inputs.LodFiles);
			BuildMeshLods(result.Mesh, lods, workers, stop);
			if (store && BuffersUnchanged(inputs.Buffers))
				store->Write(result.Key, EncodeStoredMesh(result.Mesh));
		}
		// Each file once, as the watch follows it: a model and its LOD file may read the same buffer.
		std::vector<std::filesystem::path> listed;
		for (auto* files : { &inputs.LodFiles, &inputs.Buffers })
			for (auto& file : *files)
			{
				auto normal = std::filesystem::absolute(file.Path).lexically_normal();
				if (std::ranges::find(listed, normal) != listed.end())
					continue;
				listed.push_back(std::move(normal));
				result.Inputs.push_back(std::move(file.Path));
				result.InputContents.push_back(std::move(file.Bytes));
			}
		return result;
	}
}
