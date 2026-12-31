// Generic scene file commands (docs/DataModelDesign.md, FD-10). Game-specific generators live in
// the game roots, for example Games/Samples/Tools.

#include "PlayerContent.hpp"
#include "ProjectUpgrade.hpp"
#include "Assets/ContentIndex.hpp"
#include "Assets/DerivedData.hpp"

#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Raven/Scene/SceneProject.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace Raven;

	// Generous for 100k-entity scenes; a corrupt length still cannot allocate without bound.
	constexpr std::size_t SceneLimit = std::size_t{ 1 } << 30;

	float Number(std::string_view s)
	{
		float value;
		const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
		if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || !std::isfinite(value))
			throw std::invalid_argument("Expected a finite number");
		return value;
	}

	// A scene file, or a binary user-data file (docs/UserData.md): its 24-byte header (magic,
	// version, reserved, payload checksum) wraps the same codec.
	SceneFile ReadScene(const std::filesystem::path& path)
	{
		const auto bytes = Files::ReadBinary(path, SceneLimit);
		constexpr std::string_view userData = "RVNUDATA";
		constexpr std::size_t header = 24;
		if (bytes.size() >= header && std::memcmp(bytes.data(), userData.data(), userData.size()) == 0)
		{
			const auto payload = std::span(bytes).subspan(header);
			std::uint64_t checksum = 0;
			std::memcpy(&checksum, bytes.data() + 16, sizeof(checksum));
			if (checksum != ECS::Detail::StableHash(std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size())))
				throw std::runtime_error("User data checksum mismatch: the file is damaged");
			return SceneFile::Decode(payload);
		}
		return SceneFile::Decode(bytes);
	}

	// Sets one Vec3 field of the labeled entity's TransformComponent.
	void EditTransform(SceneFile& file, std::string_view label, std::string_view field, Vec3 value)
	{
		const auto entity = std::find_if(file.Entities.begin(), file.Entities.end(),
			[&](const SceneFile::Entity& candidate) { return candidate.Label == label; });
		if (entity == file.Entities.end())
			throw std::invalid_argument("No entity is labeled '" + std::string(label) + "'");
		const auto component = std::find_if(file.Components.begin(), file.Components.end(),
			[](const SceneFile::Component& candidate) { return candidate.Type == "Raven::ECS::TransformComponent"; });
		if (component == file.Components.end())
			throw std::invalid_argument("The scene stores no transforms");
		const auto row = std::find(component->Entities.begin(), component->Entities.end(), entity->Id);
		if (row == component->Entities.end())
			throw std::invalid_argument("The entity has no transform");
		for (std::size_t index = 0; index < component->Fields.size(); ++index)
			if (component->Fields[index].Name == field && component->Fields[index].Size == sizeof(Vec3))
			{
				const auto offset = component->FieldOffset(index) +
					static_cast<std::size_t>(row - component->Entities.begin()) * sizeof(Vec3);
				std::memcpy(component->Values.data() + offset, &value, sizeof(Vec3));
				return;
			}
		throw std::invalid_argument("The stored transform has no field " + std::string(field));
	}

	// The commands that work on stores rather than one scene: the derived-data store and a content root's project and
	// models. Nothing when the arguments name none of them.
	std::optional<int> RunStoreCommand(int argc, char** argv)
	{
		// Empties the derived-data store (docs/CrowdsDesign.md, section 24); its entries are made again when used.
		if (argc == 2 && std::string_view(argv[1]) == "clear-derived-data")
		{
			const auto folder = DevelopmentDerivedDataFolder();
			const auto removed = ClearDerivedData(folder);
			std::cout << "Removed " << removed << " files from " << PathToUtf8(folder) << '\n';
			return 0;
		}
		if (argc == 3 && std::string_view(argv[2]) == "upgrade-project")
		{
			std::cout << UpgradeProject(std::filesystem::absolute(argv[1])) << '\n';
			return 0;
		}
		if (argc == 3 && std::string_view(argv[2]) == "list")
		{
			std::cout << ListProject(std::filesystem::absolute(argv[1]));
			return 0;
		}
		// A model's part table (docs/RenderingContentDesign.md, FD-23): new parts get IDs, and parts the file
		// no longer has are reported, so a renamed part can be repaired in its sidecar.
		if (argc == 4 && std::string_view(argv[2]) == "import-model")
		{
			std::vector<std::string> report;
			const auto update = ImportModel(std::filesystem::absolute(argv[1]) / std::filesystem::path(argv[3]), report);
			for (const auto& line : report)
				std::cout << line << '\n';
			std::cout << update.Updated.Parts.size() << " part(s); " << update.Added.size() << " added, "
				<< update.Missing.size() << " missing" << (update.Changed ? "; sidecar written" : "") << '\n';
			return update.Missing.empty() ? 0 : 2;
		}
		if (argc == 6 && std::string_view(argv[2]) == "rename-part")
		{
			std::cout << RenamePart(std::filesystem::absolute(argv[1]) / std::filesystem::path(argv[3]), argv[4], argv[5]) << '\n';
			return 0;
		}
		return std::nullopt;
	}
}

int main(int argc, char** argv)
{
	try
	{
		if (const auto result = RunStoreCommand(argc, argv))
			return *result;
		if (argc < 4)
			throw std::invalid_argument("Usage: RavenSceneTool <Content-root> "
				"<validate|dump|apply|position|rotation|scale|stage-player> <scene-or-destination> [arguments] | "
				"<Content-root> <upgrade-project|list> | <Content-root> import-model <model.fbx> | "
				"<Content-root> rename-part <model.fbx> <old name path> <new name path> | clear-derived-data");
		const auto root = std::filesystem::absolute(argv[1]);
		const std::string_view command(argv[2]);
		const std::filesystem::path input(argv[3]);
		if (command == "stage-player")
		{
			if (argc < 6 || (argc - 4) % 2 != 0)
				throw std::invalid_argument("stage-player <destination> --scene <UUID> [--scene <UUID>] [--asset <UUID>]");
			std::vector<AssetId> scenes, extras;
			for (int i = 4; i < argc; i += 2)
			{
				const std::string_view option(argv[i]);
				if (option == "--scene")
					scenes.push_back(AssetId::Parse(argv[i + 1]));
				else if (option == "--asset")
					extras.push_back(AssetId::Parse(argv[i + 1]));
				else
					throw std::invalid_argument("Unknown stage-player option");
			}
			const auto project = SceneProject::Decode(
				Files::ReadBinary(root / "Project.ravenproject", 1024 * 1024), root / "Project.ravenproject");
			StagePlayerContent(project, root, input, scenes, extras);
			std::cout << "Staged player content\n";
			return 0;
		}
		if (command == "validate")
		{
			const auto file = ReadScene(input);
			std::cout << "Valid scene: " << file.Entities.size() << " entities, " << file.Components.size()
				<< " component types, " << file.Unknown.size() << " unknown sections\n";
			return 0;
		}
		if (command == "dump")
		{
			const auto text = ReadScene(input).ToText();
			if (argc == 5)
				Files::WriteAtomic(argv[4], std::as_bytes(std::span(text.data(), text.size())));
			else
				std::cout << text;
			return 0;
		}
		if (command == "apply")
		{
			if (argc != 5)
				throw std::invalid_argument("apply <text> <scene>");
			std::ifstream stream(input, std::ios::binary);
			const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			if (!stream && !stream.eof())
				throw std::runtime_error("Cannot read " + input.string());
			SceneFile::FromText(text).Save(argv[4]);
			std::cout << "Saved scene " << argv[4] << '\n';
			return 0;
		}
		if (command == "position" || command == "rotation" || command == "scale")
		{
			if (argc != 8)
				throw std::invalid_argument("position|rotation|scale <scene> <label> <X> <Y> <Z>");
			auto file = ReadScene(input);
			const std::string field = command == "position" ? "Position" : command == "rotation" ? "Rotation" : "Scale";
			EditTransform(file, argv[4], field, { Number(argv[5]), Number(argv[6]), Number(argv[7]) });
			file.Save(input);
			std::cout << "Saved scene " << input.string() << '\n';
			return 0;
		}
		throw std::invalid_argument("Unknown scene command");
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
