#include "Animation/AnimationGraph.hpp"
#include "Audio/SoundEvent.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Renderer/Shaders/ShaderLibrary.hpp"
#include "PlayerContent.hpp"

#include "Assets/AssetDependencies.hpp"
#include "Assets/AssetKinds.hpp"
#include "Assets/AssetPath.hpp"
#include "Assets/ContentIndex.hpp"
#include "Assets/DerivedData.hpp"
#include "Assets/MeshImport.hpp"
#include "Scene/ProjectText.hpp"
#include "Raven/Assets/AssetId.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace Raven
{
	namespace
	{
		struct SelectedScene
		{
			const SceneDescription* Description;
			std::vector<std::byte> Bytes;
		};

		std::string ManifestPath(const std::filesystem::path& path)
		{
			const auto text = path.lexically_normal().generic_u8string();
			return { reinterpret_cast<const char*>(text.data()), text.size() };
		}

		// Players ship SPIR-V only (B0 contract 7): a material shader written in HLSL is staged compiled,
		// beside its source name, and its record names the compiled file.
		bool CompilesForPlayer(const AssetRecord& asset)
		{
			return asset.Kind == AssetKind::Shader && LowercaseExtension(asset.SourcePath) == ".hlsl";
		}

		std::filesystem::path PlayerPath(const AssetRecord& asset)
		{
			auto path = asset.SourcePath.lexically_normal();
			if (CompilesForPlayer(asset))
				path += ".spv";
			return path;
		}

		void WriteAssetRecord(std::ostream& manifest, const AssetCatalog& catalog, const AssetRecord& asset)
		{
			const auto* kind = FindAssetKind(asset.Kind);
			if (!kind || !kind->SceneDependency || kind->Keyword.empty())
				throw std::invalid_argument("This kind cannot be included as a player asset: " + asset.Id.ToString());
			manifest << "asset " << kind->Keyword << ' ' << asset.Id.ToString() << ' ' << std::quoted(ManifestPath(PlayerPath(asset)));
			// A texture's record also carries its color space.
			if (asset.Kind == AssetKind::Texture)
				manifest << ' ' << (catalog.GetTexture({ asset.Id }).ColorSpace == TextureColorSpace::SRGB ? "srgb" : "linear");
			// A model part's record also carries its name path (FD-23), an animation its clip name.
			if (!asset.Part.empty())
				manifest << ' ' << kind->NameKey << ' ' << std::quoted(asset.Part);
			// And a mesh its model's LOD files and setting (docs/CrowdsDesign.md, CR2 and section 22); the sizes come last,
			// since they take the rest of the line.
			if (const auto files = FormatLodFiles(asset.Lods, ' '); !files.empty())
				manifest << ' ' << files.substr(0, files.size() - 1);
			if (HasLodSizes(asset.Lods))
				manifest << " lods " << FormatLodSettings(asset.Lods);
			manifest << '\n';
		}

		// Puts one asset's files where the player reads them: a material shader compiled, every other file copied, with the
		// files a model reads beside it and a mesh's derived data in the package's store.
		void StageAsset(const AssetRecord& record, const std::filesystem::path& source, const std::filesystem::path& destination,
			const DerivedDataStore* development, const DerivedDataStore& package)
		{
			const auto target = destination / PlayerPath(record);
			std::filesystem::create_directories(target.parent_path());
			if (CompilesForPlayer(record))
			{
				const auto scratch = std::filesystem::temp_directory_path() / ("raven-shader-" + AssetId::Generate().ToString());
				const auto shaderSource = ResolveAssetPath(source, record.SourcePath);
				auto compiled = CompileMaterialFragment(shaderSource, scratch / "fragment");
				CompiledHlsl vertex;
				if (compiled.Error.empty() && DeclaresVertexOffset(Files::ReadBinary(shaderSource, 1024 * 1024)))
					vertex = CompileOffsetVertex(shaderSource, scratch / "vertex");
				std::error_code ignored;
				std::filesystem::remove_all(scratch, ignored);
				if (!compiled.Error.empty() || !vertex.Error.empty())
					throw std::runtime_error("Cannot compile material shader " + PathToUtf8(record.SourcePath) + ": " +
						compiled.Error + vertex.Error);
				Files::WriteAtomic(target, std::as_bytes(std::span(compiled.Words)));
				// The vertex offset's program sits beside it as <source>.vert.spv (B0 contract 2).
				if (!vertex.Words.empty())
				{
					auto vertexTarget = target;
					vertexTarget.replace_extension(".vert.spv");
					Files::WriteAtomic(vertexTarget, std::as_bytes(std::span(vertex.Words)));
				}
				return;
			}
			const auto file = ResolveAssetPath(source, record.SourcePath);
			std::filesystem::copy_file(file, target, std::filesystem::copy_options::skip_existing);
			// The other files a model reads sit beside it, in the player too: a mesh's LOD files and the glTF buffers of each
			// (ImportMesh's inputs), or a skeleton's or clip's buffers. A mesh also ships made, so the player never makes
			// its LODs (docs/CrowdsDesign.md, section 24); one this machine made before is reused.
			std::vector<std::filesystem::path> beside;
			if (record.Kind == AssetKind::Mesh)
			{
				auto mesh = ImportMesh(ReadModelBytes(file), file, record.Part, record.Lods, development);
				if (!package.Write(mesh.Key, EncodeStoredMesh(mesh.Mesh)))
					throw std::runtime_error("Cannot keep the made mesh of " + PathToUtf8(record.SourcePath) + " in " +
						PathToUtf8(package.GetRoot()));
				beside = std::move(mesh.Inputs);
			}
			else if (record.Kind == AssetKind::Skeleton || record.Kind == AssetKind::Animation)
				beside = ListModelBuffers(ReadModelBytes(file), file);
			for (const auto& other : beside)
			{
				const auto relative = other.lexically_normal().lexically_relative(file.parent_path());
				if (relative.empty() || *relative.begin() == "..")
					throw std::runtime_error(PathToUtf8(record.SourcePath) + " reads " + PathToUtf8(other) + ", outside its folder");
				std::filesystem::create_directories((target.parent_path() / relative).parent_path());
				std::filesystem::copy_file(other, target.parent_path() / relative, std::filesystem::copy_options::skip_existing);
			}
		}

		// Stages every required asset, with the meshes' derived data in the package's own store, filled from this
		// machine's store where it has the entries.
		void StageAssets(const SceneProjectDefinition& project, const std::filesystem::path& source,
			const std::filesystem::path& destination, const std::set<AssetId>& assets)
		{
			std::optional<DerivedDataStore> development;
			if (const auto folder = FindDevelopmentDerivedData())
				development.emplace(*folder, true, DevelopmentUnusedDays());
			const DerivedDataStore package(destination / "DerivedData", true, 0);
			for (const auto& id : assets)
				StageAsset(project.Catalog.Get(id), source, destination, development ? &*development : nullptr, package);
		}
	}

	void StagePlayerContent(const SceneProjectDefinition& project, const std::filesystem::path& source,
		const std::filesystem::path& destination, std::span<const AssetId> scenes, std::span<const AssetId> extras)
	{
		if (scenes.empty())
			throw std::invalid_argument("The player profile needs at least one scene");

		std::set<AssetId> requiredAssets;
		const auto require = [&](AssetId id, AssetKind kind)
		{
			if (project.Catalog.Get(id).Kind != kind)
				throw std::invalid_argument("Incorrect player asset kind for " + id.ToString());
			requiredAssets.insert(id);
		};
		requiredAssets.insert(extras.begin(), extras.end());

		std::vector<SelectedScene> selected;
		std::set<AssetId> selectedIds;
		for (const auto& id : scenes)
		{
			if (!selectedIds.insert(id).second)
				throw std::invalid_argument("Duplicate player scene: " + id.ToString());
			const auto found = std::ranges::find(project.Scenes, id, &SceneDescription::Id);
			if (found == project.Scenes.end())
				throw std::invalid_argument("Unknown player scene: " + id.ToString());
			auto bytes = Files::ReadBinary(ResolveAssetPath(source, found->SourcePath), std::size_t{ 1 } << 30);
			// A scene's dependencies are its AssetRef fields, tagged with their asset type (FD-08).
			ForEachAssetRef(SceneFile::Decode(bytes), require);
			selected.push_back({ &*found, std::move(bytes) });
		}

		// A sound event and an animation graph play their clips and a material samples its textures, so the player
		// needs them too.
		for (const auto& id : std::set<AssetId>(requiredAssets))
		{
			const auto& record = project.Catalog.Get(id);
			const auto path = ResolveAssetPath(source, record.SourcePath);
			if (record.Kind == AssetKind::Sound)
				ExpandSoundClips(ParseSoundEvent(Files::ReadBinary(path, 1024 * 1024), path), require);
			else if (record.Kind == AssetKind::Material)
				ExpandMaterialDependencies(ParseMaterial(Files::ReadBinary(path, 1024 * 1024), path), require);
			else if (record.Kind == AssetKind::AnimationGraph)
				ExpandGraphClips(ParseAnimationGraph(Files::ReadBinary(path, 1024 * 1024), path), require);
		}

		// raven-project 3 with a generated index (docs/RenderingContentDesign.md, B0 contract 9): the
		// player reads its assets from these records and never scans for sidecars.
		std::ostringstream manifest;
		manifest.imbue(std::locale::classic());
		manifest << ProjectText::Header << "\n# Generated by RavenSceneTool stage-player.\n"
			<< ProjectText::FormatSettings(project.Settings);
		manifest << "content index\n";
		for (const auto& id : requiredAssets)
			WriteAssetRecord(manifest, project.Catalog, project.Catalog.Get(id));
		for (const auto& scene : selected)
			manifest << "asset scene " << scene.Description->Id.ToString() << ' '
				<< std::quoted(ManifestPath(scene.Description->SourcePath)) << '\n';
		for (const auto& scene : selected)
			manifest << "scene " << scene.Description->Id.ToString() << '\n';

		if (!std::filesystem::create_directory(destination))
			throw std::invalid_argument("Player content destination must be a new directory");
		StageAssets(project, source, destination, requiredAssets);
		for (const auto& scene : selected)
		{
			const auto target = destination / scene.Description->SourcePath.lexically_normal();
			std::filesystem::create_directories(target.parent_path());
			Files::WriteAtomic(target, scene.Bytes);
		}
		const auto text = manifest.str();
		const auto bytes = std::as_bytes(std::span(text.data(), text.size()));
		const auto projectPath = destination / "Project.ravenproject";
		// The player must start with the project's own settings.
		if (!(SceneProject::Decode(bytes, projectPath).Settings == project.Settings))
			throw std::runtime_error("The staged project lost or changed a project setting");
		Files::WriteAtomic(projectPath, bytes);
	}
}
