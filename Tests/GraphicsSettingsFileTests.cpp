// Guards the player's saved graphics settings (Core/GraphicsSettingsFile.hpp): a profile from before the render scale
// reads with the automatic one, a chosen scale survives a save, and each setting the command line names is kept
// alone. A player's choice would otherwise be lost, or replaced by a run's options, without any error.

#include "../RavenEngine/Private/Core/GraphicsSettingsFile.hpp"
#include "../RavenEngine/Private/Core/UserData.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Support/Check.hpp"

#include <chrono>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace RavenTests
{
	using namespace Raven;
	namespace fs = std::filesystem;

	// A profile as the engine wrote it before the render scale: medium quality, SMAA and a sharpening of 0.25, none of
	// them a default, so a record that failed to read cannot pass for this one.
	constexpr std::string_view ThreeFieldProfile = R"(raven-scene-text 1
entity 0000000000000001
component "Raven::GraphicsSettingsRecord" 431c9c8b23f824d7
field "Quality" u8 1 1 1 0000000000000000 1
field "Smoothing" i32 1 1 1 0000000000000000 4
field "Sharpening" f32 0 1 1 0000000000000000 4
row 0000000000000001 | 1 | 1 | 0.25
end
)";

	fs::path FreshRoot()
	{
		const auto root = fs::temp_directory_path() /
			("raven-graphics-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::remove_all(root);
		return root;
	}

	void OlderProfileIsAutomatic(const fs::path& root)
	{
		ECS::Registry registry;
		registry.Register<GraphicsSettingsRecord>();
		UserDataService store(registry, root);
		store.SetFormat(GraphicsSettingsFile, UserDataFormat::Text);
		fs::create_directories(root);
		Files::WriteAtomic(store.GetPath(GraphicsSettingsFile), std::as_bytes(std::span(ThreeFieldProfile)));
		RAVEN_CHECK(store.Has<GraphicsSettingsRecord>(GraphicsSettingsFile));
		const auto record = store.Get<GraphicsSettingsRecord>(GraphicsSettingsFile);
		RAVEN_CHECK(record.Quality == GraphicsQuality::Medium);
		RAVEN_CHECK(record.Smoothing == AntiAliasing::Smaa);
		RAVEN_CHECK(record.Sharpening == 0.25f);
		RAVEN_CHECK(record.RenderScale == GraphicsSettings::AutomaticRenderScale);
	}

	void RenderScaleRoundTrips(const fs::path& root)
	{
		ECS::Registry registry;
		registry.Register<GraphicsSettingsRecord>();
		{
			UserDataService store(registry, root);
			store.SetFormat(GraphicsSettingsFile, UserDataFormat::Text);
			GraphicsSettingsRecord record;
			record.RenderScale = 0.75f;
			store.Set(GraphicsSettingsFile, record);
			RAVEN_CHECK(store.Save(GraphicsSettingsFile));
		}
		// A second store reads the file, not the first one's memory.
		UserDataService store(registry, root);
		store.SetFormat(GraphicsSettingsFile, UserDataFormat::Text);
		RAVEN_CHECK(store.Get<GraphicsSettingsRecord>(GraphicsSettingsFile).RenderScale == 0.75f);
	}

	void CommandLineKeepsItsFields()
	{
		// The two differ in every field, so a field taken from the wrong one shows.
		const GraphicsSettings current{ GraphicsQuality::Low, AntiAliasing::None, 0.1f, 0.6f };
		const GraphicsSettings saved{ GraphicsQuality::Medium, AntiAliasing::Smaa, 0.9f, 0.8f };

		RAVEN_CHECK(KeepCommandLineSettings(current, saved, false, false, false, false) == saved);
		RAVEN_CHECK(KeepCommandLineSettings(current, saved, true, true, true, true) == current);

		auto expected = saved;
		expected.Quality = current.Quality;
		RAVEN_CHECK(KeepCommandLineSettings(current, saved, true, false, false, false) == expected);
		expected = saved;
		expected.Smoothing = current.Smoothing;
		RAVEN_CHECK(KeepCommandLineSettings(current, saved, false, true, false, false) == expected);
		expected = saved;
		expected.Sharpening = current.Sharpening;
		RAVEN_CHECK(KeepCommandLineSettings(current, saved, false, false, true, false) == expected);
		expected = saved;
		expected.RenderScale = current.RenderScale;
		RAVEN_CHECK(KeepCommandLineSettings(current, saved, false, false, false, true) == expected);
	}
}

int main()
{
	const auto root = RavenTests::FreshRoot();
	const int result = RavenTests::Run("GraphicsSettingsFileTests", [&]
	{
		RavenTests::OlderProfileIsAutomatic(root / "a");
		RavenTests::RenderScaleRoundTrips(root / "b");
		RavenTests::CommandLineKeepsItsFields();
	});
	std::error_code ignored;
	std::filesystem::remove_all(root, ignored);
	return result;
}
