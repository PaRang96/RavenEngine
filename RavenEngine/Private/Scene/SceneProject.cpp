#include "Raven/Scene/SceneProject.hpp"

#include "Assets/AssetKinds.hpp"
#include "Assets/ContentIndex.hpp"
#include "Assets/AssetPath.hpp"
#include "Assets/SettledFileWatch.hpp"
#include "Audio/AudioClip.hpp"
#include "Core/GraphicsSettingsFile.hpp"
#include "Scene/ProjectText.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/TextFormat.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Text/StringTables.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace Raven
{
	namespace
	{
		std::vector<std::byte> ReadProject(const std::filesystem::path& path)
		{
			return Files::ReadBinary(path, 4 * 1024 * 1024);
		}

		// The project text, then a NUL and the content fingerprint: the reload service compares these
		// bytes, so a new or edited sidecar or asset file republishes the project (B0 contract 9).
		std::vector<std::byte> ReadProjectInputs(const std::filesystem::path& path)
		{
			auto bytes = ReadProject(path);
			bytes.push_back(std::byte{ 0 });
			const auto fingerprint = ContentFingerprint(path.parent_path());
			bytes.insert(bytes.end(), fingerprint.begin(), fingerprint.end());
			return bytes;
		}

		// Development writes the sidecars of new imported files.
		SceneProjectDefinition DecodeDevelopment(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			return SceneProject::Decode(bytes, path, true);
		}


		// A record of any kind but scene and texture, after its keyword and ID: its source path; a model part adds its name
		// path (FD-23), an animation its clip name (docs/SkeletalAnimationDesign.md, T1).
		AssetRecord ReadFileRecord(AssetId id, std::string_view keyword, std::istream& input)
		{
			std::string source, setting;
			if (!(input >> std::quoted(source)))
				throw std::runtime_error("expected source path");
			const auto& kind = *FindAssetKindByKeyword(keyword);
			std::string part;
			LodSettings lods;
			bool more = !kind.NameKey.empty() && input >> setting;
			if (more && setting == kind.NameKey)
			{
				if (!(input >> std::quoted(part)) || part.empty())
					throw std::runtime_error("expected " + std::string(kind.NameKey) + " \"<name>\" after the path");
				more = static_cast<bool>(input >> setting);
			}
			// A mesh's record also carries its model's LOD files and setting (docs/CrowdsDesign.md, CR2 and section 23).
			while (more && kind.Kind == AssetKind::Mesh && setting == "lod-file")
			{
				ReadLodFile(input, lods);
				more = static_cast<bool>(input >> setting);
			}
			if (more && kind.Kind == AssetKind::Mesh && setting == "lods")
				ReadLodSizes(input, lods);
			else if (more)
				throw std::runtime_error("expected " + std::string(kind.NameKey) + " \"<name>\" after the path");
			return { id, kind.Kind, PathFromUtf8(source), part, lods };
		}

		void RegisterAsset(SceneProjectDefinition& result, std::vector<AssetId>& order, int version, std::string_view keyword,
			std::istream& input)
		{
			std::string identity, source, setting;
			if (!(input >> identity))
				throw std::runtime_error("expected asset UUID");
			const auto id = AssetId::Parse(identity);
			if (keyword == "scene")
			{
				if (!(input >> std::quoted(source)))
					throw std::runtime_error("expected scene UUID and path");
				result.Catalog.Register({ id, AssetKind::Scene, PathFromUtf8(source) });
				if (version == 2)
					order.push_back(id);
			}
			else if (keyword == "texture")
			{
				if (!(input >> std::quoted(source) >> setting) || (setting != "srgb" && setting != "linear"))
					throw std::runtime_error("expected texture UUID, PNG path and srgb/linear");
				result.Catalog.Register(TextureAssetDesc{ id, PathFromUtf8(source), setting == "srgb" ? TextureColorSpace::SRGB : TextureColorSpace::Linear });
			}
			else
				result.Catalog.Register(ReadFileRecord(id, keyword, input));
		}

		// A project setting's line after its key; false for a key that is none.
		bool ReadSetting(ProjectSettings& settings, const std::string& kind, std::istream& input)
		{
			if (kind == "fixed-step")
			{
				double rate = 0.0;
				if (!(input >> rate) || !(rate >= ProjectText::MinFixedStepRate && rate <= ProjectText::MaxFixedStepRate))
					throw std::runtime_error(std::format("expected fixed-step rate in Hz, from {} to {}",
						ProjectText::MinFixedStepRate, ProjectText::MaxFixedStepRate));
				settings.FixedStepRate = rate;
			}
			else if (kind == "physics-limits")
			{
				std::int64_t bodies = 0, pairs = 0, contacts = 0;
				const auto valid = [](std::int64_t value)
				{
					return value >= ProjectText::MinPhysicsCapacity && value <= ProjectText::MaxPhysicsCapacity;
				};
				if (!(input >> bodies >> pairs >> contacts) || !valid(bodies) || !valid(pairs) || !valid(contacts))
					throw std::runtime_error(std::format("expected physics-limits bodies, body pairs and contact "
						"constraints, each from {} to {}", ProjectText::MinPhysicsCapacity, ProjectText::MaxPhysicsCapacity));
				settings.Physics = { static_cast<std::uint32_t>(bodies), static_cast<std::uint32_t>(pairs),
					static_cast<std::uint32_t>(contacts) };
			}
			else if (kind == "graphics-defaults")
			{
				std::string quality, smoothing;
				float sharpening = -1.0f;
				input >> quality >> smoothing >> sharpening;
				const auto tier = FindGraphicsWord<GraphicsQuality>(GraphicsQualityWords, quality);
				const auto mode = FindGraphicsWord<AntiAliasing>(AntiAliasingWords, smoothing);
				if (!input || !tier || !mode || !(sharpening >= 0.0f && sharpening <= 1.0f))
					throw std::runtime_error("expected graphics-defaults low, medium or high; taa, smaa or none; "
						"and a sharpening from 0 to 1");
				settings.GraphicsDefaults = GraphicsSettings{ *tier, *mode, sharpening };
			}
			else if (kind == "source-language")
			{
				std::string tag;
				if (!(input >> tag) || Text::NormalizeLanguageTag(tag) != tag)
					throw std::runtime_error("expected source-language and a BCP 47 tag, such as en or pt-BR");
				settings.SourceLanguage = tag;
			}
			else
				return false;
			return true;
		}

		// A line of the scene order or of a packaged index (and a raven-project 2 record); false for a key that is none.
		bool ReadContentLine(SceneProjectDefinition& result, std::vector<AssetId>& order, bool& indexed, int version,
			const std::string& kind, std::istream& input)
		{
			if (version == 3 && kind == "scene")
			{
				// The scene order (F4 and the startup scene); the files carry their IDs.
				std::string identity;
				if (!(input >> identity))
					throw std::runtime_error("expected scene UUID");
				order.push_back(AssetId::Parse(identity));
			}
			else if (version == 3 && kind == "content")
			{
				std::string mode;
				if (!(input >> mode) || mode != "index")
					throw std::runtime_error("expected content index");
				indexed = true;
			}
			else if (version == 3 && kind == "asset")
			{
				std::string keyword;
				if (!indexed || !(input >> keyword) || !FindAssetKindByKeyword(keyword))
					throw std::runtime_error("asset records belong to a packaged index, after 'content index'");
				RegisterAsset(result, order, version, keyword, input);
			}
			else if (version == 2 && FindAssetKindByKeyword(kind))
				RegisterAsset(result, order, version, kind, input);
			else
				return false;
			return true;
		}

		// The ordered scenes first, then any other scene in path order, so every scene can be opened.
		void ListScenes(SceneProjectDefinition& result, const std::vector<AssetId>& order)
		{
			std::set<AssetId> listed;
			for (const auto& id : order)
			{
				const auto* record = result.Catalog.Find(id);
				if (!record || record->Kind != AssetKind::Scene)
					throw std::runtime_error("The scene order names " + id.ToString() + ", which is no scene in the content");
				if (listed.insert(id).second)
					result.Scenes.push_back({ id, record->SourcePath });
			}
			std::vector<SceneDescription> unlisted;
			for (const auto& record : result.Catalog.GetRecords())
				if (record.Kind == AssetKind::Scene && !listed.contains(record.Id))
					unlisted.push_back({ record.Id, record.SourcePath });
			std::sort(unlisted.begin(), unlisted.end(),
				[](const SceneDescription& left, const SceneDescription& right) { return left.SourcePath < right.SourcePath; });
			result.Scenes.insert(result.Scenes.end(), unlisted.begin(), unlisted.end());
			if (result.Scenes.empty())
				throw std::runtime_error("project needs at least one scene");
		}

		// Every record's file is there and of its kind.
		void CheckSources(const AssetCatalog& catalog, const std::filesystem::path& root)
		{
			for (const auto& record : catalog.GetRecords())
			{
				const auto source = ResolveAssetPath(root, record.SourcePath);
				if (!std::filesystem::is_regular_file(source))
					throw std::runtime_error("Missing project source: " + PathToUtf8(source));
				if (!AcceptsSource(record.Kind, source))
					throw std::runtime_error("Incorrect source type for " + record.Id.ToString() + ": expected " +
						std::string(AssetKindName(record.Kind)));
			}
		}
	}

	SceneProjectDefinition SceneProject::Decode(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return Decode(bytes, path, false);
	}

	// raven-project 2 lists every asset; 3 (docs/RenderingContentDesign.md, B0 contract 9) keeps only
	// project settings and the scene order, takes asset identity from sidecars and file headers, and
	// lists assets only as a packaged player's generated index (`content index`). Both are read, as
	// the version policy asks (docs/DataModelDesign.md, FD-10). Bytes after a NUL are the content
	// fingerprint the reload service compares (ReadProjectInputs) and are not project text.
	SceneProjectDefinition SceneProject::Decode(std::span<const std::byte> bytes, const std::filesystem::path& path,
		bool createSidecars)
	{
		SceneProjectDefinition result;
		result.SourceBytes.assign(bytes.begin(), bytes.end());
		const auto textEnd = std::find(bytes.begin(), bytes.end(), std::byte{ 0 });
		const auto* text = bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data());
		std::istringstream file(std::string(text, static_cast<std::size_t>(textEnd - bytes.begin())));
		std::string line;
		int version = 0;
		bool indexed = false;
		std::vector<AssetId> order;
		std::size_t lineNumber = 0;
		while (std::getline(file, line))
		{
			++lineNumber;
			StripComment(line);
			std::istringstream input(line);
			input.imbue(std::locale::classic());
			std::string kind;
			if (!(input >> kind))
				continue;
			try
			{
				if (version == 0)
				{
					if (kind != "raven-project" || !(input >> version) || (version != 2 && version != 3))
						throw std::runtime_error("expected raven-project 3 (or 2)");
				}
				else if (!ReadSetting(result.Settings, kind, input) && !ReadContentLine(result, order, indexed, version, kind, input))
				{
					// Tolerant (FD-10): records a later version adds are skipped by this reader.
					Log(LogLevel::Warning, "Project line " + std::to_string(lineNumber) + ": unknown record '" + kind +
						"' skipped");
					continue;
				}
				std::string extra;
				if (input >> extra)
					throw std::runtime_error("unexpected project field: " + extra);
			}
			catch (const std::exception& error)
			{
				throw std::runtime_error("project line " + std::to_string(lineNumber) + ": " + error.what());
			}
		}
		if (version == 0 || file.bad())
			throw std::runtime_error("project needs a supported header");

		const auto root = path.parent_path();
		if (version == 3 && !indexed)
		{
			auto content = ScanContent(root, createSidecars);
			for (const auto& problem : content.Problems)
				Log(LogLevel::Warning, "Content: " + problem);
			for (auto& asset : content.Assets)
			{
				if (asset.Kind == AssetKind::Texture)
					result.Catalog.Register(TextureAssetDesc{ asset.Id, asset.Source,
						asset.ColorSpace.value_or(TextureColorSpace::SRGB) });
				else
					result.Catalog.Register({ asset.Id, asset.Kind, asset.Source, asset.Part, asset.Lods });
			}
		}
		ListScenes(result, order);
		CheckSources(result.Catalog, root);
		return result;
	}

	struct SceneProject::Impl
	{
		Impl(VulkanContext& renderer, std::filesystem::path root, bool watch, bool meshes, bool textures, AssetServices services)
			: Root(std::filesystem::absolute(std::move(root)).lexically_normal()), Path(Root / "Project.ravenproject"),
			  Current(SceneProject::Decode(ReadProjectInputs(Path), Path, watch)), Assets(renderer, Root, meshes, textures, services),
			  Settings(Current.Settings)
		{
			if (watch)
			{
				// No retry after a failure: the inputs include the content fingerprint, so any content
				// change (a fixed scene, a new file) re-imports through the reload service's audit. A retry
				// would rescan the content and repeat its warnings several times a second.
				Watch = std::make_unique<SettledFileWatch<SceneProjectDefinition>>(Path,
					"project", ImporterVersion::Project, ReadProjectInputs, DecodeDevelopment, Current.SourceBytes);
				Log(LogLevel::Info, "Watching project " + PathToUtf8(Path));
			}
			Log(LogLevel::Info, "Scene content root " + PathToUtf8(Root));
		}

		const std::filesystem::path Root;
		const std::filesystem::path Path;
		SceneProjectDefinition Current;
		AssetStore Assets;
		std::unique_ptr<SettledFileWatch<SceneProjectDefinition>> Watch;
		// As the session started; a committed edit changes Current only.
		const ProjectSettings Settings;
	};

	SceneProject::SceneProject(VulkanContext& renderer, std::filesystem::path root, bool watch, bool meshes, bool textures,
		AssetServices services)
		: m_Impl(std::make_unique<Impl>(renderer, std::move(root), watch, meshes, textures, services)) {}
	SceneProject::~SceneProject() = default;
	const AssetCatalog& SceneProject::GetCatalog() const noexcept { return m_Impl->Current.Catalog; }
	AssetStore& SceneProject::GetAssets() noexcept { return m_Impl->Assets; }
	const std::filesystem::path& SceneProject::GetContentRoot() const noexcept { return m_Impl->Root; }
	std::span<const SceneDescription> SceneProject::GetScenes() const noexcept { return m_Impl->Current.Scenes; }
	const ProjectSettings& SceneProject::GetSettings() const noexcept { return m_Impl->Settings; }
	std::optional<SceneProjectDefinition> SceneProject::TakeUpdate()
	{
		return m_Impl->Watch ? m_Impl->Watch->Take() : std::nullopt;
	}
	bool SceneProject::IsCurrent(const SceneProjectDefinition& candidate) const { return ReadProjectInputs(m_Impl->Path) == candidate.SourceBytes; }
	bool SceneProject::IsWatching() const noexcept { return m_Impl->Watch != nullptr; }

	std::string SceneProject::ReportPublished(std::chrono::duration<double, std::milli> publish)
	{
		return m_Impl->Watch ? m_Impl->Watch->Published(publish) : std::string("not watched");
	}
	void SceneProject::Commit(SceneProjectDefinition& candidate) noexcept
	{
		m_Impl->Current.Catalog.Swap(candidate.Catalog);
		m_Impl->Current.Scenes.swap(candidate.Scenes);
		m_Impl->Current.SourceBytes.swap(candidate.SourceBytes);
		// Settings are committed whole, so a new setting needs no line here; they apply at the next start.
		if (!(candidate.Settings == m_Impl->Current.Settings))
		{
			m_Impl->Current.Settings = candidate.Settings;
			Log(LogLevel::Warning, "Project settings changed; they apply when the host restarts");
		}
	}
}
