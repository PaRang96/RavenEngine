#include "Assets/ContentIndex.hpp"

#include "Animation/AnimationGraph.hpp"
#include "Assets/AssetKinds.hpp"
#include "Assets/GltfModel.hpp"
#include "Assets/ModelFile.hpp"
#include "Assets/ModelLods.hpp"
#include "Raven/Assets/Model.hpp"
#include "Audio/SoundEvent.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/TextFormat.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		// Sidecars are a few lines; a larger file is not one.
		constexpr std::size_t MaxSidecarBytes = 64 * 1024;
		// Enough for a scene file's ID section and for any sound event.
		constexpr std::size_t MaxHeaderBytes = 64;
		constexpr std::size_t MaxSoundEventBytes = 1024 * 1024;
		constexpr std::size_t MaxMaterialBytes = 1024 * 1024;
		constexpr std::size_t MaxGraphBytes = 1024 * 1024;

		std::string Relative(const std::filesystem::path& path, const std::filesystem::path& root)
		{
			return PathToUtf8(path.lexically_relative(root).lexically_normal());
		}

		std::vector<std::byte> ReadPrefix(const std::filesystem::path& path, std::size_t count)
		{
			std::ifstream file(path, std::ios::binary);
			std::vector<std::byte> bytes(count);
			file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count));
			bytes.resize(static_cast<std::size_t>(file.gcount()));
			return bytes;
		}

		// Files the scan considers: sidecars, Raven formats with an ID header, and importable sources.
		enum class Role { None, Sidecar, OwnFormat, Imported };

		Role RoleOf(const std::filesystem::path& path, AssetKind& kind)
		{
			const auto extension = LowercaseExtension(path);
			if (extension == SidecarExtension)
				return Role::Sidecar;
			for (const auto& info : AssetKinds)
			{
				// A model's skeleton and clips share its extensions; the file itself is the mesh.
				if (!info.IsFileBacked() || info.InsideModel ||
					std::find(info.Extensions.begin(), info.Extensions.end(), extension) == info.Extensions.end())
					continue;
				kind = info.Kind;
				return info.IdInHeader ? Role::OwnFormat : Role::Imported;
			}
			return Role::None;
		}

		bool Skipped(const std::filesystem::path& relative)
		{
			// Hidden folders (editor and VCS state) never hold assets.
			for (const auto& part : relative)
			{
				const auto text = PathToUtf8(part);
				if (!text.empty() && text.front() == '.')
					return true;
			}
			return false;
		}

		void WriteSidecar(const std::filesystem::path& path, const Sidecar& sidecar)
		{
			const auto text = FormatSidecar(sidecar);
			Files::WriteAtomic(path, std::as_bytes(std::span(text.data(), text.size())));
		}
	}

	namespace
	{
		// A model's line of a sidecar, after its key: its LODs, parts, skeleton and clips. False for a key that is none of
		// them; throws the reason a line is wrong.
		bool ReadModelLine(Sidecar& result, const std::string& key, std::istream& input)
		{
			std::string value;
			if (key == "lods")
				ReadLodSizes(input, result.Lods);
			else if (key == "lod-file")
				ReadLodFile(input, result.Lods);
			else if (key == "part")
			{
				SidecarPart part;
				if (!(input >> std::quoted(part.Path) >> value) || part.Path.empty())
					throw std::runtime_error("expected part \"<name path>\" <uuid>");
				part.Id = AssetId::Parse(value);
				for (const auto& other : result.Parts)
					if (other.Path == part.Path || other.Id == part.Id)
						throw std::runtime_error("repeats a part's name path or ID");
				result.Parts.push_back(std::move(part));
			}
			else if (key == "skeleton")
			{
				if (!(input >> value) || result.Skeleton)
					throw std::runtime_error("expected one skeleton <uuid>");
				result.Skeleton = AssetId::Parse(value);
			}
			else if (key == "clip")
			{
				SidecarPart clip;
				if (!(input >> std::quoted(clip.Path) >> value) || clip.Path.empty())
					throw std::runtime_error("expected clip \"<name>\" <uuid>");
				clip.Id = AssetId::Parse(value);
				for (const auto& other : result.Clips)
					if (other.Path == clip.Path || other.Id == clip.Id)
						throw std::runtime_error("repeats a clip's name or ID");
				result.Clips.push_back(std::move(clip));
			}
			else
				return false;
			return true;
		}
	}

	Sidecar ParseSidecar(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		Sidecar result;
		std::istringstream file(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
		std::string line;
		bool header = false;
		std::size_t number = 0;
		while (std::getline(file, line))
		{
			++number;
			// Part names are quoted and may contain # (FD-23's repeats, Name#2).
			StripComment(line);
			std::istringstream input(line);
			input.imbue(std::locale::classic());
			std::string key, value;
			if (!(input >> key))
				continue;
			const auto fail = [&](const std::string& reason)
			{
				throw std::runtime_error(PathToUtf8(path) + " line " + std::to_string(number) + ": " + reason);
			};
			if (!header)
			{
				int version = 0;
				if (key != "raven-asset" || !(input >> version) || version != 1)
					fail("expected raven-asset 1");
				header = true;
			}
			else if (key == "id")
			{
				if (!(input >> value))
					fail("expected an asset UUID");
				result.Id = AssetId::Parse(value);
			}
			else if (key == "kind")
			{
				const auto* kind = (input >> value) ? FindAssetKindByKeyword(value) : nullptr;
				if (!kind || kind->IdInHeader || kind->InsideModel || !kind->IsFileBacked())
					fail("expected kind texture, mesh or audio");
				result.Kind = kind->Kind;
			}
			else if (key == "color-space")
			{
				if (!(input >> value) || (value != "srgb" && value != "linear"))
					fail("expected color-space srgb or linear");
				result.ColorSpace = value == "srgb" ? TextureColorSpace::SRGB : TextureColorSpace::Linear;
			}
			else
			{
				bool known = false;
				try
				{
					known = ReadModelLine(result, key, input);
				}
				catch (const std::exception& problem)
				{
					fail(problem.what());
				}
				if (!known)
					Log(LogLevel::Warning, PathToUtf8(path) + " line " + std::to_string(number) + ": unknown key '" + key + "' skipped");
			}
		}
		if (!header || !result.Id.IsValid() || result.Kind == AssetKind::Unknown)
			throw std::runtime_error(PathToUtf8(path) + ": a sidecar needs raven-asset 1, an id and a kind");
		if (result.Kind == AssetKind::Texture && !result.ColorSpace)
			result.ColorSpace = TextureColorSpace::SRGB;
		if ((!result.Parts.empty() || result.Skeleton || !result.Clips.empty() || result.Lods != LodSettings{}) &&
			result.Kind != AssetKind::Mesh)
			throw std::runtime_error(PathToUtf8(path) + ": only a model has parts, a skeleton, clips or LODs");
		if (!result.Clips.empty() && !result.Skeleton)
			throw std::runtime_error(PathToUtf8(path) + ": clips need the model's skeleton line");
		return result;
	}

	LodSettings ReadLodSettings(std::istream& input)
	{
		constexpr const char* Expected = "expected lods off, or up to 4 sizes from 1 down to above 0, each smaller than the "
			"one before";
		LodSettings result;
		std::string word;
		std::size_t count = 0;
		while (input >> word)
		{
			if (word == "off" && count == 0)
			{
				if (input >> word)
					throw std::runtime_error(Expected);
				result.Off = true;
				return result;
			}
			float size = 0.0f;
			const auto* end = word.data() + word.size();
			const auto [read, error] = std::from_chars(word.data(), end, size);
			if (error != std::errc{} || read != end || count == result.Sizes.size() ||
				!(size > 0.0f && size <= 1.0f) || (count != 0 && size >= result.Sizes[count - 1]))
				throw std::runtime_error(Expected);
			result.Sizes[count++] = size;
		}
		if (count == 0)
			throw std::runtime_error(Expected);
		return result;
	}

	std::string FormatLodSettings(const LodSettings& settings)
	{
		if (settings.Off)
			return "off";
		std::string text;
		for (const float size : settings.Sizes)
			if (size > 0.0f)
				text += (text.empty() ? "" : " ") + std::format("{}", size);
		return text;
	}

	void ReadLodSizes(std::istream& input, LodSettings& settings)
	{
		auto files = std::move(settings.Files);
		settings = ReadLodSettings(input);
		settings.Files = std::move(files);
	}

	bool HasLodSizes(const LodSettings& settings) noexcept
	{
		return settings.Off || std::ranges::any_of(settings.Sizes, [](float size) { return size > 0.0f; });
	}

	void ReadLodFile(std::istream& input, LodSettings& settings)
	{
		std::uint32_t level = 0;
		std::string name;
		if (!(input >> level >> std::quoted(name)) || level == 0 || level > settings.Files.size() || name.empty() ||
			PathFromUtf8(name).has_parent_path() || !settings.Files[level - 1].empty())
			throw std::runtime_error("expected lod-file <1 to 4> \"<file name beside the model>\", once per LOD");
		settings.Files[level - 1] = std::move(name);
	}

	std::string FormatLodFiles(const LodSettings& settings, char separator)
	{
		std::ostringstream text;
		for (std::size_t index = 0; index < settings.Files.size(); ++index)
			if (!settings.Files[index].empty())
				text << "lod-file " << index + 1 << ' ' << std::quoted(settings.Files[index]) << separator;
		return text.str();
	}

	std::string FormatSidecar(const Sidecar& sidecar)
	{
		std::string text = "raven-asset 1\nid " + sidecar.Id.ToString() + "\nkind " +
			std::string(AssetKindKeyword(sidecar.Kind)) + '\n';
		if (sidecar.Kind == AssetKind::Texture)
			text += std::string("color-space ") +
				(sidecar.ColorSpace.value_or(TextureColorSpace::SRGB) == TextureColorSpace::SRGB ? "srgb" : "linear") + '\n';
		if (HasLodSizes(sidecar.Lods))
			text += "lods " + FormatLodSettings(sidecar.Lods) + '\n';
		text += FormatLodFiles(sidecar.Lods, '\n');
		for (const auto& part : sidecar.Parts)
		{
			std::ostringstream line;
			line << "part " << std::quoted(part.Path) << ' ' << part.Id.ToString() << '\n';
			text += line.str();
		}
		if (sidecar.Skeleton)
			text += "skeleton " + sidecar.Skeleton->ToString() + '\n';
		for (const auto& clip : sidecar.Clips)
		{
			std::ostringstream line;
			line << "clip " << std::quoted(clip.Path) << ' ' << clip.Id.ToString() << '\n';
			text += line.str();
		}
		return text;
	}

	namespace
	{
		// The file's names in its order, each with its recorded ID or a new one derived from the model, the prefix
		// and the name, so every import of the same file agrees; recorded entries it lacks follow, kept and listed.
		bool MatchTable(AssetId model, std::string_view prefix, const std::vector<SidecarPart>& recorded,
			const std::vector<std::string>& names, std::vector<SidecarPart>& table, std::vector<SidecarPart>& added,
			std::vector<SidecarPart>& missing)
		{
			table.clear();
			for (const auto& name : names)
			{
				const auto known = std::find_if(recorded.begin(), recorded.end(),
					[&](const SidecarPart& entry) { return entry.Path == name; });
				if (known != recorded.end())
					table.push_back(*known);
				else
				{
					table.push_back({ name, DeriveAssetId(model, std::string(prefix) + name) });
					added.push_back(table.back());
				}
			}
			for (const auto& entry : recorded)
				if (std::find(names.begin(), names.end(), entry.Path) == names.end())
				{
					table.push_back(entry);
					missing.push_back(entry);
				}
			return table.size() != recorded.size() || !std::equal(table.begin(), table.end(), recorded.begin(),
				[](const SidecarPart& left, const SidecarPart& right) { return left.Path == right.Path && left.Id == right.Id; });
		}
	}

	PartTableUpdate UpdatePartTable(const Sidecar& sidecar, const std::vector<std::string>& parts)
	{
		PartTableUpdate result;
		result.Updated = sidecar;
		if (sidecar.Kind != AssetKind::Mesh || (parts.size() < 2 && sidecar.Parts.empty()))
			return result;
		result.Changed = MatchTable(sidecar.Id, "part/", sidecar.Parts, parts, result.Updated.Parts, result.Added, result.Missing);
		return result;
	}

	ClipTableUpdate UpdateClipTable(const Sidecar& sidecar, bool skeleton, const std::vector<std::string>& clips)
	{
		ClipTableUpdate result;
		result.Updated = sidecar;
		if (sidecar.Kind != AssetKind::Mesh || (!skeleton && !sidecar.Skeleton && sidecar.Clips.empty()))
			return result;
		// A skeleton keeps its line when the file loses it, as a part does, so references to it fail with a clear
		// message rather than a new ID's absence.
		if (skeleton && !sidecar.Skeleton)
		{
			result.Updated.Skeleton = DeriveAssetId(sidecar.Id, "skeleton");
			result.AddedSkeleton = true;
		}
		result.MissingSkeleton = !skeleton && sidecar.Skeleton;
		// Clips belong to the skeleton: a file without one records none (node animation is not skeletal).
		const auto names = skeleton ? clips : std::vector<std::string>{};
		result.Changed = MatchTable(sidecar.Id, "clip/", sidecar.Clips, names, result.Updated.Clips, result.Added,
			result.Missing) || result.AddedSkeleton;
		return result;
	}

	AssetId DeriveAssetId(AssetId base, std::string_view name)
	{
		// FNV-1a, then a full avalanche (the splitmix64 finalizer), so names that differ in one character
		// still give unrelated IDs.
		const auto mix = [](std::uint64_t value)
		{
			value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
			value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
			return value ^ (value >> 31);
		};
		const auto text = base.ToString() + "/" + std::string(name);
		const auto high = mix(ECS::Detail::StableHash(text));
		const auto low = mix(ECS::Detail::StableHash(text, high ^ 0x9e3779b97f4a7c15ull));
		std::array<std::uint8_t, 16> bytes{};
		for (std::size_t index = 0; index < 8; ++index)
		{
			bytes[index] = static_cast<std::uint8_t>(high >> (56 - 8 * index));
			bytes[8 + index] = static_cast<std::uint8_t>(low >> (56 - 8 * index));
		}
		// Version 4 and the RFC variant, as every Raven asset ID has.
		bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0f) | 0x40);
		bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3f) | 0x80);
		std::string uuid;
		constexpr char Hex[] = "0123456789abcdef";
		for (std::size_t index = 0; index < bytes.size(); ++index)
		{
			if (index == 4 || index == 6 || index == 8 || index == 10)
				uuid += '-';
			uuid += Hex[bytes[index] >> 4];
			uuid += Hex[bytes[index] & 0x0f];
		}
		return AssetId::Parse(uuid);
	}

	namespace
	{
		// Writes bytes unless the file already holds exactly them. Every development scan re-imports models,
		// and a rewrite would look like a new save to the file watcher, which would scan again.
		bool WriteIfChanged(const std::filesystem::path& path, std::span<const std::byte> bytes)
		{
			std::error_code error;
			if (std::filesystem::is_regular_file(path, error) && std::filesystem::file_size(path, error) == bytes.size() &&
				!error)
			{
				const auto existing = Files::ReadBinary(path, bytes.size());
				if (std::equal(existing.begin(), existing.end(), bytes.begin(), bytes.end()))
					return false;
			}
			Files::WriteAtomic(path, bytes);
			return true;
		}

		// A glTF model's materials as material files under "<stem>.materials/", and its embedded images as
		// files under "<stem>.images/", each with a sidecar (docs/VisualQualityDesign.md, V-E). IDs derive from
		// the model's, so a re-import produces the same files, and only files that differ are written. Images
		// beside the model keep their sidecars, or get one with a derived ID.
		void ImportGltfMaterials(const std::filesystem::path& source, AssetId model, std::vector<std::string>& report)
		{
			const auto materials = ReadGltfMaterials(ReadModelBytes(source), source);
			const auto folder = source.parent_path();
			const auto name = PathToUtf8(source.filename());
			std::size_t written = 0;
			std::vector<AssetId> images;
			for (std::size_t index = 0; index < materials.Images.size(); ++index)
			{
				const auto& image = materials.Images[index];
				const auto file = folder / image.File;
				if (!image.Embedded.empty())
				{
					std::filesystem::create_directories(file.parent_path());
					written += WriteIfChanged(file, image.Embedded) ? 1 : 0;
				}
				else if (!std::filesystem::is_regular_file(file))
					throw std::runtime_error(name + " samples " + PathToUtf8(image.File) + ", which is not beside it");
				const auto sidecarPath = SidecarPath(file);
				Sidecar sidecar{ DeriveAssetId(model, "image/" + PathToUtf8(image.File.generic_u8string())), AssetKind::Texture,
					image.Srgb ? TextureColorSpace::SRGB : TextureColorSpace::Linear, {} };
				if (std::filesystem::is_regular_file(sidecarPath))
				{
					// A sidecar already there keeps its ID; the importer sets only the color space the model uses.
					auto existing = ParseSidecar(Files::ReadBinary(sidecarPath, MaxSidecarBytes), sidecarPath);
					sidecar.Id = existing.Id;
					if (existing.ColorSpace != sidecar.ColorSpace)
					{
						WriteSidecar(sidecarPath, sidecar);
						++written;
					}
				}
				else
				{
					WriteSidecar(sidecarPath, sidecar);
					++written;
				}
				images.push_back(sidecar.Id);
			}
			const auto materialFolder = folder / PathFromUtf8(PathToUtf8(source.stem()) + ".materials");
			// A model without materials (a test character) gets no folder.
			if (!materials.Materials.empty())
				std::filesystem::create_directories(materialFolder);
			for (std::size_t index = 0; index < materials.Materials.size(); ++index)
			{
				auto text = materials.Materials[index].Text;
				for (std::size_t image = 0; image < images.size(); ++image)
				{
					const auto token = "{image " + std::to_string(image) + "}";
					for (auto at = text.find(token); at != std::string::npos; at = text.find(token))
						text.replace(at, token.size(), images[image].ToString());
				}
				const auto id = DeriveAssetId(model, "material/" + std::to_string(index));
				text.insert(text.find('\n') + 1, "id " + id.ToString() + "\n");
				written += WriteIfChanged(materialFolder / PathFromUtf8(std::to_string(index) + ".ravenmaterial"),
					std::as_bytes(std::span(text.data(), text.size()))) ? 1 : 0;
			}
			// Reported only when the import changed something.
			if (written != 0)
				report.push_back(name + ": " + std::to_string(materials.Materials.size()) + " materials and " +
					std::to_string(materials.Images.size()) + " images, " + std::to_string(written) + " files written");
		}
	}

	namespace
	{
		// glTF's two files are one format.
		bool SameModelFormat(const std::filesystem::path& left, const std::filesystem::path& right)
		{
			const auto family = [](const std::filesystem::path& path)
			{
				const auto extension = LowercaseExtension(path);
				return extension == ".glb" ? std::string(".gltf") : extension;
			};
			return family(left) == family(right);
		}
	}

	std::optional<std::uint32_t> LodFileLevel(const std::filesystem::path& model, const std::filesystem::path& file)
	{
		if (file.parent_path() != model.parent_path() || !AcceptsSource(AssetKind::Mesh, file) || !SameModelFormat(model, file))
			return std::nullopt;
		const auto stem = PathToUtf8(file.stem());
		const auto split = SplitLodName(stem);
		if (!split || split->Lod == 0 || split->Lod >= RAVEN_MESH_LODS || split->Base != PathToUtf8(model.stem()))
			return std::nullopt;
		return split->Lod;
	}

	bool IsLodFile(const std::filesystem::path& file)
	{
		// Decided by LodFileLevel over the files beside it, so the scan and the import always agree.
		if (!AcceptsSource(AssetKind::Mesh, file) || !SplitLodName(PathToUtf8(file.stem())))
			return false;
		std::error_code error;
		for (std::filesystem::directory_iterator it(file.parent_path(), error), end; !error && it != end; it.increment(error))
			if (it->path() != file && AcceptsSource(AssetKind::Mesh, it->path()) && LodFileLevel(it->path(), file))
				return true;
		return false;
	}

	namespace
	{
		// The files beside a model named as its LODs, by level; a level two files claim (Knight_LOD1.gltf and .glb) keeps
		// the first by name.
		std::array<std::string, RAVEN_MESH_LODS - 1> FindLodFiles(const std::filesystem::path& source, std::vector<std::string>& report)
		{
			std::array<std::string, RAVEN_MESH_LODS - 1> files{};
			std::vector<std::filesystem::path> candidates;
			std::error_code error;
			for (std::filesystem::directory_iterator it(source.parent_path(), error), end; !error && it != end; it.increment(error))
				if (it->is_regular_file(error) && LodFileLevel(source, it->path()))
					candidates.push_back(it->path());
			std::sort(candidates.begin(), candidates.end());
			for (const auto& candidate : candidates)
			{
				auto& file = files[*LodFileLevel(source, candidate) - 1];
				const auto name = PathToUtf8(candidate.filename());
				if (file.empty())
					file = name;
				else
					report.push_back(name + " repeats LOD" + std::to_string(*LodFileLevel(source, candidate)) + " of " +
						PathToUtf8(source.filename()) + ", which " + file + " holds; it is not used");
			}
			return files;
		}
	}

	PartTableUpdate ImportModel(const std::filesystem::path& source, std::vector<std::string>& report)
	{
		const auto sidecarPath = SidecarPath(source);
		const auto name = PathToUtf8(source.filename());
		// A model without a sidecar yet gets one, as the content scan would give it.
		std::error_code missing;
		const bool created = !std::filesystem::exists(sidecarPath, missing);
		if (created && !AcceptsSource(AssetKind::Mesh, source))
			throw std::invalid_argument(PathToUtf8(source) + " is not a model file");
		const auto sidecar = created ? Sidecar{ AssetId::Generate(), AssetKind::Mesh, std::nullopt, {} }
			: ParseSidecar(Files::ReadBinary(sidecarPath, MaxSidecarBytes), sidecarPath);
		if (created)
			report.push_back(name + ": new model, ID " + sidecar.Id.ToString());
		const bool model = sidecar.Kind == AssetKind::Mesh;
		const auto bytes = model ? ReadModelBytes(source) : std::vector<std::byte>{};
		auto update = UpdatePartTable(sidecar, model ? ListModelParts(bytes, source) : std::vector<std::string>{});
		for (const auto& part : update.Added)
			report.push_back(name + ": new part \"" + part.Path + "\" got ID " + part.Id.ToString());
		for (const auto& part : update.Missing)
			report.push_back(name + ": part \"" + part.Path + "\" (" + part.Id.ToString() + ") is no longer in the file; "
				"if it was renamed, run RavenSceneTool <Content> rename-part <model> \"" + part.Path +
				"\" \"<new name path>\", and references to it keep working");
		// Its skeleton and clips (docs/SkeletalAnimationDesign.md, T1).
		const bool skeleton = model && !ReadModelSkeleton(bytes, source).Joints.empty();
		const auto clips = UpdateClipTable(update.Updated, skeleton, skeleton ? ListModelClips(bytes, source) : std::vector<std::string>{});
		if (clips.AddedSkeleton)
			report.push_back(name + ": its skeleton got ID " + clips.Updated.Skeleton->ToString());
		if (clips.MissingSkeleton)
			report.push_back(name + ": its skeleton (" + sidecar.Skeleton->ToString() + ") is no longer in the file");
		for (const auto& clip : clips.Added)
			report.push_back(name + ": new clip \"" + clip.Path + "\" got ID " + clip.Id.ToString());
		for (const auto& clip : clips.Missing)
			report.push_back(name + ": clip \"" + clip.Path + "\" (" + clip.Id.ToString() + ") is no longer in the file; "
				"if it was renamed, write the new name on its line in " + PathToUtf8(sidecarPath.filename()) +
				", and references to it keep working");
		update.Updated = clips.Updated;
		// Its LOD files, by their names (docs/CrowdsDesign.md, section 22, layer 2).
		bool lodsChanged = false;
		if (model)
		{
			auto& lods = update.Updated.Lods;
			const auto files = FindLodFiles(source, report);
			for (std::size_t index = 0; index < files.size(); ++index)
			{
				if (files[index] == lods.Files[index])
					continue;
				report.push_back(name + ": LOD" + std::to_string(index + 1) + (files[index].empty() ? " has no file now"
					: " is " + files[index]));
				lods.Files[index] = files[index];
				lodsChanged = true;
			}
		}
		update.Changed = update.Changed || clips.Changed || lodsChanged || created;
		if (update.Changed)
			WriteSidecar(sidecarPath, update.Updated);
		const auto extension = LowercaseExtension(source);
		if (sidecar.Kind == AssetKind::Mesh && (extension == ".gltf" || extension == ".glb"))
			ImportGltfMaterials(source, update.Updated.Id, report);
		return update;
	}

	std::filesystem::path SidecarPath(const std::filesystem::path& source)
	{
		auto path = source;
		path += SidecarExtension;
		return path;
	}

	namespace
	{
		// One scan of a content root: the index it fills, and who holds each ID.
		class ContentScan
		{
		public:
			ContentScan(const std::filesystem::path& root, bool createSidecars) : m_Root(root), m_CreateSidecars(createSidecars) {}

			// One file of the root, by its role. A problem with it is recorded, never thrown.
			void Add(const std::filesystem::path& file)
			{
				AssetKind kind = AssetKind::Unknown;
				const auto role = RoleOf(file, kind);
				const auto relative = Relative(file, m_Root);
				try
				{
					if (role == Role::Sidecar)
						AddSidecar(file, relative);
					else if (role == Role::Imported)
						AddImported(file, kind, relative);
					else if (role == Role::OwnFormat)
						AddOwnFormat(file, kind, relative);
				}
				catch (const std::exception& problem)
				{
					m_Index.Problems.push_back(problem.what());
				}
			}

			ContentIndex Take()
			{
				std::sort(m_Index.Assets.begin(), m_Index.Assets.end(),
					[](const ContentAsset& left, const ContentAsset& right) { return left.Source < right.Source; });
				return std::move(m_Index);
			}

		private:
			// The file that declared an ID and its entry in the index.
			struct Owner
			{
				std::filesystem::path File;
				std::size_t Entry = 0;
				bool Sidecar = false;
			};

			bool Claim(ContentAsset asset, const std::filesystem::path& file, bool sidecar)
			{
				const auto [entry, added] = m_Owners.emplace(asset.Id, Owner{ file, m_Index.Assets.size(), sidecar });
				if (!added)
					return false;
				m_Index.Assets.push_back(std::move(asset));
				return true;
			}

			static std::filesystem::file_time_type Written(const std::filesystem::path& file)
			{
				std::error_code ignored;
				return std::filesystem::last_write_time(file, ignored);
			}

			void AddSidecar(const std::filesystem::path& file, const std::string& relative)
			{
				auto source = file;
				source.replace_extension();
				std::error_code error;
				if (!std::filesystem::is_regular_file(source, error))
				{
					m_Index.Problems.push_back(relative + " has no source file beside it (an orphaned sidecar); it is skipped");
					return;
				}
				if (IsLodFile(source))
				{
					m_Index.Problems.push_back(relative + " is the sidecar of another model's LOD file, which is not a model of "
						"its own; it is skipped: delete it");
					return;
				}
				auto sidecar = ParseSidecar(Files::ReadBinary(file, MaxSidecarBytes), file);
				if (!AcceptsSource(sidecar.Kind, source))
				{
					m_Index.Problems.push_back(relative + " names kind " + std::string(AssetKindKeyword(sidecar.Kind)) +
						", which does not match its source; it is skipped");
					return;
				}
				const auto sourcePath = source.lexically_relative(m_Root).lexically_normal();
				// Development keeps a model's part table in step with the file, so re-exports keep their
				// IDs and a vanished part is reported, never silently dropped (FD-23).
				if (m_CreateSidecars && sidecar.Kind == AssetKind::Mesh)
				{
					std::vector<std::string> report;
					try
					{
						sidecar = ImportModel(source, report).Updated;
					}
					catch (const std::exception& problem)
					{
						m_Index.Problems.push_back(relative + ": its parts could not be read: " + problem.what());
					}
					for (auto& line : report)
						m_Index.Problems.push_back(std::move(line));
				}
				for (const auto& part : sidecar.Parts)
					if (!Claim({ part.Id, AssetKind::Mesh, sourcePath, std::nullopt, part.Path, sidecar.Lods }, file, true))
						m_Index.Problems.push_back(relative + ": part \"" + part.Path + "\" repeats the ID " +
							part.Id.ToString() + "; it is skipped");
				if (sidecar.Skeleton && !Claim({ *sidecar.Skeleton, AssetKind::Skeleton, sourcePath, std::nullopt, {} }, file, true))
					m_Index.Problems.push_back(relative + ": its skeleton repeats the ID " + sidecar.Skeleton->ToString() +
						"; it is skipped");
				for (const auto& clip : sidecar.Clips)
					if (!Claim({ clip.Id, AssetKind::Animation, sourcePath, std::nullopt, clip.Path }, file, true))
						m_Index.Problems.push_back(relative + ": clip \"" + clip.Path + "\" repeats the ID " +
							clip.Id.ToString() + "; it is skipped");
				ContentAsset asset{ sidecar.Id, sidecar.Kind, sourcePath, sidecar.ColorSpace, {}, sidecar.Lods };
				if (!Claim(asset, file, true))
					ResolveRepeat(sidecar, std::move(asset), file, relative);
			}

			// Two sidecars with one ID: a copied file and its copied sidecar. The copy is the sidecar written later,
			// whatever the path order; it gets a new ID. Equal times cannot tell them apart, so nothing is rewritten and
			// the later path is skipped.
			void ResolveRepeat(Sidecar& sidecar, ContentAsset asset, const std::filesystem::path& file, const std::string& relative)
			{
				auto& owner = m_Owners[asset.Id];
				const auto original = Relative(owner.File, m_Root);
				const auto ownerTime = owner.Sidecar ? Written(owner.File) : std::filesystem::file_time_type::max();
				const auto thisTime = Written(file);
				if (!m_CreateSidecars || ownerTime == thisTime)
				{
					m_Index.Problems.push_back(relative + " repeats the ID of " + original +
						(m_CreateSidecars ? "; neither is newer, so it is skipped: delete the copy's sidecar to give it a new ID"
							: "; it is skipped"));
					return;
				}
				if (thisTime > ownerTime)
				{
					sidecar.Id = AssetId::Generate();
					WriteSidecar(file, sidecar);
					asset.Id = sidecar.Id;
					Claim(asset, file, true);
					m_Index.Problems.push_back(relative + " repeated the ID of " + original + ", which is older; it got the new ID " +
						sidecar.Id.ToString());
					return;
				}
				// The earlier path is the copy: it takes the new ID, and this file keeps the original.
				auto copy = ParseSidecar(Files::ReadBinary(owner.File, MaxSidecarBytes), owner.File);
				copy.Id = AssetId::Generate();
				WriteSidecar(owner.File, copy);
				auto moved = owner;
				m_Index.Assets[moved.Entry].Id = copy.Id;
				m_Owners.erase(asset.Id);
				m_Owners.emplace(copy.Id, moved);
				Claim(asset, file, true);
				m_Index.Problems.push_back(original + " repeated the ID of " + relative + ", which is older; it got the new ID " +
					copy.Id.ToString());
			}

			void AddImported(const std::filesystem::path& file, AssetKind kind, const std::string& relative)
			{
				// A model's LOD file belongs to it (docs/CrowdsDesign.md, section 23).
				std::error_code error;
				if ((kind == AssetKind::Mesh && IsLodFile(file)) || std::filesystem::exists(SidecarPath(file), error))
					return;
				if (!m_CreateSidecars)
				{
					m_Index.Problems.push_back(relative + " has no sidecar; it is not part of the content");
					return;
				}
				Sidecar sidecar{ AssetId::Generate(), kind, kind == AssetKind::Texture
					? std::optional<TextureColorSpace>(TextureColorSpace::SRGB) : std::nullopt };
				WriteSidecar(SidecarPath(file), sidecar);
				Claim({ sidecar.Id, kind, file.lexically_relative(m_Root).lexically_normal(), sidecar.ColorSpace }, SidecarPath(file), true);
				Log(LogLevel::Info, "New asset " + relative + ": wrote its sidecar with ID " + sidecar.Id.ToString());
			}

			void AddOwnFormat(const std::filesystem::path& file, AssetKind kind, const std::string& relative)
			{
				AssetId id;
				if (kind == AssetKind::Scene)
					id = ReadSceneFileId(ReadPrefix(file, MaxHeaderBytes));
				else if (kind == AssetKind::Sound)
					id = ParseSoundEvent(Files::ReadBinary(file, MaxSoundEventBytes), file).Id;
				else if (kind == AssetKind::Material)
					id = ParseMaterial(Files::ReadBinary(file, MaxMaterialBytes), file).Id;
				else if (kind == AssetKind::AnimationGraph)
					id = ParseAnimationGraph(Files::ReadBinary(file, MaxGraphBytes), file).Id;
				if (!id.IsValid())
				{
					m_Index.Problems.push_back(relative + " has no asset ID in its header; run RavenSceneTool upgrade-project");
					return;
				}
				if (!Claim({ id, kind, file.lexically_relative(m_Root).lexically_normal(), std::nullopt }, file, false))
					m_Index.Problems.push_back(relative + " repeats an ID already used; it is skipped");
			}

			const std::filesystem::path& m_Root;
			const bool m_CreateSidecars;
			ContentIndex m_Index;
			std::map<AssetId, Owner> m_Owners;
		};
	}

	ContentIndex ScanContent(const std::filesystem::path& root, bool createSidecars)
	{
		std::vector<std::filesystem::path> files;
		std::error_code error;
		for (std::filesystem::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error))
			if (it->is_regular_file(error) && !Skipped(it->path().lexically_relative(root)))
				files.push_back(it->path());
		if (error)
			throw std::runtime_error("Cannot scan the content root " + PathToUtf8(root) + ": " + error.message());
		std::sort(files.begin(), files.end());
		ContentScan scan(root, createSidecars);
		for (const auto& file : files)
			scan.Add(file);
		return scan.Take();
	}

	std::vector<std::byte> ContentFingerprint(const std::filesystem::path& root)
	{
		std::vector<std::string> lines;
		std::error_code error;
		for (std::filesystem::recursive_directory_iterator it(root, error), end; !error && it != end; it.increment(error))
		{
			if (!it->is_regular_file(error) || Skipped(it->path().lexically_relative(root)))
				continue;
			AssetKind kind = AssetKind::Unknown;
			const auto role = RoleOf(it->path(), kind);
			if (role == Role::None)
				continue;
			std::string line = Relative(it->path(), root) + '|' + std::to_string(it->file_size(error)) + '|' +
				std::to_string(static_cast<long long>(it->last_write_time(error).time_since_epoch().count()));
			if (role == Role::Sidecar)
			{
				// Sidecars are small: their content, not only their size and time, decides.
				const auto bytes = ReadPrefix(it->path(), MaxSidecarBytes);
				line.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
			}
			lines.push_back(std::move(line));
		}
		std::sort(lines.begin(), lines.end());
		std::vector<std::byte> bytes;
		for (const auto& line : lines)
		{
			const auto* data = reinterpret_cast<const std::byte*>(line.data());
			bytes.insert(bytes.end(), data, data + line.size());
			bytes.push_back(std::byte{ '\n' });
		}
		return bytes;
	}
}

namespace Raven
{
	std::string RenamePart(const std::filesystem::path& source, const std::string& from, const std::string& to)
	{
		const auto sidecarPath = SidecarPath(source);
		auto sidecar = ParseSidecar(Files::ReadBinary(sidecarPath, MaxSidecarBytes), sidecarPath);
		const auto parts = ListModelParts(ReadModelBytes(source), source);
		if (std::find(parts.begin(), parts.end(), to) == parts.end())
			throw std::invalid_argument(PathToUtf8(source.filename()) + " has no part \"" + to + "\"");
		const auto old = std::find_if(sidecar.Parts.begin(), sidecar.Parts.end(),
			[&](const SidecarPart& part) { return part.Path == from; });
		if (old == sidecar.Parts.end())
			throw std::invalid_argument(PathToUtf8(sidecarPath.filename()) + " records no part \"" + from + "\"");
		const auto id = old->Id;
		std::string dropped;
		std::erase_if(sidecar.Parts, [&](const SidecarPart& part)
		{
			if (part.Path != to)
				return false;
			dropped = part.Id.ToString();
			return true;
		});
		for (auto& part : sidecar.Parts)
			if (part.Id == id)
				part.Path = to;
		WriteSidecar(sidecarPath, sidecar);
		return PathToUtf8(source.filename()) + ": part \"" + to + "\" now has " + id.ToString() + ", the ID of \"" + from + "\"" +
			(dropped.empty() ? "" : "; the ID the importer gave it, " + dropped + ", is dropped");
	}

	ModelDescription ReadModel(const std::filesystem::path& source)
	{
		const auto sidecarPath = SidecarPath(source);
		const auto sidecar = ParseSidecar(Files::ReadBinary(sidecarPath, MaxSidecarBytes), sidecarPath);
		if (sidecar.Kind != AssetKind::Mesh)
			throw std::invalid_argument(PathToUtf8(source) + " is not a model");
		std::vector<ModelClipEntry> clips;
		for (const auto& clip : sidecar.Clips)
			clips.push_back({ clip.Path, clip.Id });
		// One mesh: the file's own ID, which is that mesh already placed in the model.
		if (sidecar.Parts.empty())
		{
			ModelNode only{ PathToUtf8(source.stem()), PathToUtf8(source.stem()), -1, {}, {}, { 1.0f, 1.0f, 1.0f }, sidecar.Id, {} };
			// A glTF model's one part still has its own material.
			const auto extension = LowercaseExtension(source);
			if (extension == ".gltf" || extension == ".glb")
				for (const auto& node : ReadModelNodes(ReadModelBytes(source), source))
					if (node.Mesh && node.Material >= 0)
						only.Material = DeriveAssetId(sidecar.Id, "material/" + std::to_string(node.Material));
			return { sidecar.Id, { only }, { { only.Part, only.Material } }, sidecar.Skeleton.value_or(AssetId{}), std::move(clips) };
		}
		ModelDescription result{ sidecar.Id, {}, {}, sidecar.Skeleton.value_or(AssetId{}), std::move(clips) };
		// A glTF material, which the importer wrote under the derived ID.
		const auto materialOf = [&](std::int32_t material)
		{
			return material < 0 ? AssetId{} : DeriveAssetId(sidecar.Id, "material/" + std::to_string(material));
		};
		const auto partOf = [&](const std::string& path)
		{
			const auto part = std::find_if(sidecar.Parts.begin(), sidecar.Parts.end(),
				[&](const SidecarPart& recorded) { return recorded.Path == path; });
			if (part == sidecar.Parts.end())
				throw std::runtime_error(PathToUtf8(source) + ": part \"" + path + "\" is not in " +
					PathToUtf8(sidecarPath.filename()) + " yet; run the content scan or RavenSceneTool import-model");
			return part->Id;
		};
		const auto nodes = ReadModelNodes(ReadModelBytes(source), source);
		const auto materials = PartMaterials(nodes);
		for (const auto material : materials)
			result.Merged.push_back({ materials.size() == 1 ? sidecar.Id : partOf(MergedPartPath(material)), materialOf(material) });
		for (const auto& node : nodes)
		{
			ModelNode entry{ node.Name, node.Path, node.Parent, node.Position, EulerFromQuat(node.Rotation), node.Scale, {},
				materialOf(node.Material) };
			if (node.Mesh)
				entry.Part = partOf(node.Path);
			result.Nodes.push_back(std::move(entry));
		}
		return result;
	}
}
