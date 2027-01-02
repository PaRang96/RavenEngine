// The generic engine host (docs/DataModelDesign.md, FD-17): runs one game root from Games/<Name>
// with its module and content. Every game behavior lives in the game's module.

#include "GameBuildConfig.hpp"

#include "Raven/Core/Application.hpp"
#include "Assets/DerivedData.hpp"
#include "Core/LogSession.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Platform/Window.hpp"

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace
{
	using namespace Raven;

	// Presentation and placement options.
	struct PresentationOptions
	{
		RendererConfig Renderer;
		// Named on the command line, so the player's saved graphics settings do not replace them (V10).
		bool QualityGiven = false;
		std::optional<float> HeroPixels;
		bool AntiAliasingGiven = false;
		bool SharpeningGiven = false;
		bool RenderScaleGiven = false;
		std::optional<WindowPosition> Position;
		std::optional<std::pair<std::uint32_t, std::uint32_t>> BorderlessSize;
	};

	long long ParseInteger(std::string_view text, const char* option)
	{
		long long value = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc{} || end != text.data() + text.size())
			throw std::invalid_argument(std::string(option) + " expects whole numbers");
		return value;
	}

	// For unsigned options: no sign, and nothing above `max`, so every logged seed reads back.
	std::uint64_t ParseUnsigned(std::string_view text, const char* option, std::uint64_t max)
	{
		std::uint64_t value = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc{} || end != text.data() + text.size() || value > max)
			throw std::invalid_argument(std::format("{} expects 0 to {}", option, max));
		return value;
	}

	// Nothing for text that is not a number from `low` to `high`. from_chars reads the decimal point the same in every
	// locale.
	std::optional<float> ParseFraction(std::string_view text, float low, float high)
	{
		float value = 0.0f;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (error != std::errc{} || end != text.data() + text.size() || !(value >= low && value <= high))
			return std::nullopt;
		return value;
	}

	// The word after `option`.
	std::string_view NextWord(std::string_view option, const char* expected, int argc, char* argv[], int& index)
	{
		if (++index == argc)
			throw std::invalid_argument(std::string(option) + " expects " + expected);
		return argv[index];
	}

	// The graphics options that switch a part of the renderer or replace one of the tier's values, for comparisons.
	// Returns false when `option` is none of them.
	template<typename Next>
	bool ParseRendererSwitch(std::string_view option, const Next& next, PresentationOptions& result)
	{
		if (option == "--gi")
		{
			const auto state = next("on or off");
			if (state == "on")
				result.Renderer.GlobalIllumination = true;
			else if (state == "off")
				result.Renderer.GlobalIllumination = false;
			else
				throw std::invalid_argument("--gi expects on or off");
		}
		else if (option == "--occlusion")
		{
			const auto state = next("on or off");
			if (state == "on")
				result.Renderer.OcclusionCulling = true;
			else if (state == "off")
				result.Renderer.OcclusionCulling = false;
			else
				throw std::invalid_argument("--occlusion expects on or off");
		}
		else if (option == "--lod-error")
		{
			const auto value = ParseFraction(next("pixels from 0 to 100"), 0.0f, 100.0f);
			if (!value)
				throw std::invalid_argument("--lod-error expects pixels from 0 (every mesh in full) to 100");
			result.Renderer.LodError = *value;
		}
		else if (option == "--screen-probes")
		{
			const auto expected = std::to_string(RendererConfig::MinScreenProbeTile) + " to " +
				std::to_string(RendererConfig::MaxScreenProbeTile) + " pixels in steps of " +
				std::to_string(RendererConfig::ScreenProbeTileStep) + ", or off";
			const auto tile = next(expected.c_str());
			const auto value = ParseFraction(tile, static_cast<float>(RendererConfig::MinScreenProbeTile),
				static_cast<float>(RendererConfig::MaxScreenProbeTile));
			const auto whole = value ? static_cast<std::uint32_t>(*value) : 0u;
			if (tile == "off")
				result.Renderer.ScreenProbeTile = 0u;
			else if (value && *value == static_cast<float>(whole) && RendererConfig::IsScreenProbeTile(whole))
				result.Renderer.ScreenProbeTile = whole;
			else
				throw std::invalid_argument("--screen-probes expects " + expected);
		}
		else if (option == "--hero-pixels")
		{
			result.HeroPixels = ParseFraction(next("pixels from 0 to 10000"), 0.0f, 10000.0f);
			if (!result.HeroPixels)
				throw std::invalid_argument("--hero-pixels expects pixels from 0 (every character has its own pose) to 10000");
		}
		else
			return false;
		return true;
	}

	// The options that choose how the scene looks. Returns false when `option` is none of them.
	bool ParseGraphicsOption(std::string_view option, int argc, char* argv[], int& index, PresentationOptions& result)
	{
		const auto next = [&](const char* expected) { return NextWord(option, expected, argc, argv, index); };
		if (option == "--anti-aliasing")
		{
			const auto mode = next("taa, smaa or none");
			if (mode == "taa")
				result.Renderer.Graphics.Smoothing = AntiAliasing::Temporal;
			else if (mode == "smaa")
				result.Renderer.Graphics.Smoothing = AntiAliasing::Smaa;
			else if (mode == "none")
				result.Renderer.Graphics.Smoothing = AntiAliasing::None;
			else
				throw std::invalid_argument("--anti-aliasing expects taa, smaa or none");
			result.AntiAliasingGiven = true;
		}
		else if (option == "--sharpening")
		{
			const auto value = ParseFraction(next("a sharpening from 0 to 1"), 0.0f, 1.0f);
			if (!value)
				throw std::invalid_argument("--sharpening expects a number from 0 to 1");
			result.Renderer.Graphics.Sharpening = *value;
			result.SharpeningGiven = true;
		}
		else if (option == "--render-scale")
		{
			const auto text = next("auto or a number from 0.5 to 1");
			const auto value = text == "auto" ? std::optional(GraphicsSettings::AutomaticRenderScale) :
				ParseFraction(text, GraphicsSettings::MinRenderScale, 1.0f);
			if (!value)
				throw std::invalid_argument("--render-scale expects auto or a number from 0.5 to 1");
			result.Renderer.Graphics.RenderScale = *value;
			result.RenderScaleGiven = true;
		}
		else if (option == "--quality")
		{
			const auto quality = next("low, medium or high");
			if (quality == "low")
				result.Renderer.Graphics.Quality = GraphicsQuality::Low;
			else if (quality == "medium")
				result.Renderer.Graphics.Quality = GraphicsQuality::Medium;
			else if (quality == "high")
				result.Renderer.Graphics.Quality = GraphicsQuality::High;
			else
				throw std::invalid_argument("--quality expects low, medium or high");
			result.QualityGiven = true;
		}
		else
			return ParseRendererSwitch(option, next, result);
		return true;
	}

	// Returns false when `option` is not a presentation option.
	bool ParsePresentationOption(std::string_view option, int argc, char* argv[], int& index, PresentationOptions& result)
	{
		if (ParseGraphicsOption(option, argc, argv, index, result))
			return true;
		const auto next = [&](const char* expected) { return NextWord(option, expected, argc, argv, index); };
		if (option == "--present")
		{
			const auto mode = next("fifo, mailbox or immediate");
			if (mode == "fifo")
				result.Renderer.Present = PresentMode::Fifo;
			else if (mode == "mailbox")
				result.Renderer.Present = PresentMode::Mailbox;
			else if (mode == "immediate")
				result.Renderer.Present = PresentMode::Immediate;
			else
				throw std::invalid_argument("--present expects fifo, mailbox or immediate");
		}
		else if (option == "--max-fps")
		{
			const auto rate = ParseInteger(next("a frame rate (0 for none)"), "--max-fps");
			if (rate < 0 || rate > 10000)
				throw std::invalid_argument("--max-fps expects 0 to 10000");
			result.Renderer.MaxFrameRate = static_cast<double>(rate);
		}
		else if (option == "--gpu")
		{
			const auto type = next("discrete or integrated");
			if (type == "discrete")
				result.Renderer.Gpu = GpuPreference::Discrete;
			else if (type == "integrated")
				result.Renderer.Gpu = GpuPreference::Integrated;
			else
				throw std::invalid_argument("--gpu expects discrete or integrated");
		}
		else if (option == "--borderless")
		{
			const auto x = ParseInteger(next("<x> <y> <width> <height>"), "--borderless");
			const auto y = ParseInteger(next("<x> <y> <width> <height>"), "--borderless");
			const auto width = ParseInteger(next("<x> <y> <width> <height>"), "--borderless");
			const auto height = ParseInteger(next("<x> <y> <width> <height>"), "--borderless");
			constexpr long long Limit = 1 << 16;
			if (x < -Limit || x > Limit || y < -Limit || y > Limit || width <= 0 || width > Limit || height <= 0 || height > Limit)
				throw std::invalid_argument("--borderless expects a position and a positive size within 65536 pixels");
			result.Position = WindowPosition{ static_cast<std::int32_t>(x), static_cast<std::int32_t>(y) };
			result.BorderlessSize.emplace(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
		}
		else
			return false;
		return true;
	}

	void ApplyPresentation(const PresentationOptions& options, ApplicationConfig& config, WindowDesc& description)
	{
		config.Renderer = options.Renderer;
		config.HeroPixels = options.HeroPixels;
		config.QualityFromCommandLine = options.QualityGiven;
		config.AntiAliasingFromCommandLine = options.AntiAliasingGiven;
		config.SharpeningFromCommandLine = options.SharpeningGiven;
		config.RenderScaleFromCommandLine = options.RenderScaleGiven;
		if (options.BorderlessSize)
		{
			description.Position = options.Position;
			description.Borderless = true;
			description.Width = options.BorderlessSize->first;
			description.Height = options.BorderlessSize->second;
		}
	}

	// A packaged player's marker (scripts/BuildPlayer.py): which game it runs, the window title and
	// its data folder under the OS per-user folder.
	struct PlayerLaunch
	{
		std::string Game;
		std::string Title;
		std::filesystem::path DataFolder;
	};

	// The packager checks the name's characters; the host keeps it inside the per-user folder whatever
	// the marker holds (docs/ReleaseDesign.md, C9).
	std::filesystem::path ParseDataFolder(std::string_view text)
	{
		const auto folder = PathFromUtf8(text);
		bool valid = !folder.empty() && !folder.has_root_path();
		for (const auto& part : folder)
			valid = valid && part != "." && part != ".." && !part.empty();
		if (!valid)
			throw std::invalid_argument("Invalid player data folder: " + std::string(text));
		return folder.lexically_normal();
	}

	// Returns nothing when this is no player folder. Version 1 markers name no field, and version 2
	// no data folder.
	std::optional<PlayerLaunch> ReadPlayerLaunch(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		if (!file)
			return std::nullopt;
		PlayerLaunch result{ GameBuild::DefaultGame, {}, {} };
		std::string line;
		std::getline(file, line);
		if (line != "raven-player 1" && line != "raven-player 2" && line != "raven-player 3")
			throw std::invalid_argument("Unknown player marker: " + line);
		while (std::getline(file, line))
			if (line.starts_with("game "))
				result.Game = line.substr(5);
			else if (line.starts_with("title "))
				result.Title = line.substr(6);
			else if (line.starts_with("data "))
				result.DataFolder = ParseDataFolder(std::string_view(line).substr(5));
		if (result.Title.empty())
			result.Title = result.Game;
		if (result.DataFolder.empty())
			result.DataFolder = std::filesystem::path("RavenEngine") / result.Game;
		return result;
	}

	// Where the session keeps its files. Players write to the OS per-user folder; development keeps its data in the
	// ignored build tree, so test runs never touch a player's profile (docs/GameServicesDesign.md, FD-33).
	void ChooseFolders(ApplicationConfig& config, const std::optional<PlayerLaunch>& player, const std::string& game,
		const std::filesystem::path& executableDirectory, const std::filesystem::path& userSettings)
	{
		if (player)
			config.UserDataRoot = Paths::GetUserDataDirectory() / player->DataFolder;
		else if (GameBuild::Enabled)
			config.UserDataRoot = std::filesystem::path(GameBuild::Root) / "out" / "User" / game;
		else
			config.UserDataRoot = executableDirectory / "User" / game;
		config.UserDataRoot = config.UserDataRoot.lexically_normal();
		// Made meshes (docs/CrowdsDesign.md, section 24): a player reads the copy packaging put in its content; development
		// and staged runs make them once into the user's own folder, which every game and checkout shares.
		if (player)
			config.DerivedDataRoot = config.ContentRoot / "DerivedData";
		else if (const auto folder = FindDevelopmentDerivedData())
		{
			config.DerivedDataRoot = *folder;
			config.WriteDerivedData = true;
		}
		// Development keeps the engine's keys in the user's own Raven folder, shared by every game, and the game's editor
		// settings in its folder under version control (docs/EditorDesign.md, section 3.3).
		if (!player)
		{
			try
			{
				config.UserSettingsRoot = userSettings.empty() ? Paths::GetUserDataDirectory() / "RavenEngine" : userSettings;
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, std::string("No folder for the user's settings: ") + error.what());
			}
			if (GameBuild::Enabled)
				config.GameSettingsRoot = (std::filesystem::path(GameBuild::Root) / "Games" / game).lexically_normal();
		}
	}

	// FD-06's fatal tier (docs/DataModelDesign.md): the error is logged, then a player's game ends through the
	// crash handler, which writes a report with the log and tells the player where it is (docs/ReleaseDesign.md,
	// C3), instead of the window closing with no message. Development runs just return the error. The dump then
	// shows this catch, not the throw site; leaving the exception uncaught would keep the throw site but skip the
	// unwinding that saves user data (FD-33), which has run by the time this catch does. The logged message names
	// the cause.
	int EndOnFatalError(bool report)
	{
		if (report)
			std::abort();
		return 1;
	}

	constexpr std::string_view Usage = "Usage: RavenEngine [--game <Name>] [--scene <UUID>] [--no-watch] [--language <tag>] [--no-warning-panel] [--seed <n>] "
		"[--present fifo|mailbox|immediate] [--max-fps <rate>] [--gpu discrete|integrated] [--anti-aliasing taa|smaa|none] "
		"[--sharpening <0-1>] [--render-scale auto|<0.5-1>] [--quality low|medium|high] [--gi on|off] [--occlusion on|off] [--lod-error <pixels>] [--screen-probes <pixels>|off] [--hero-pixels <pixels>] [--borderless <x> <y> <width> <height>] [--determinism-check [ticks]] "
		"[--edit] [--edit-check [frames]] [--ui-probe] [--view-rect <x> <y> <width> <height>] [--user-settings <folder>] "
		"[--<game option>...]";
}

int main(int argc, char* argv[])
{
	// Started once the user-data folder is known; it outlives the handlers below so their lines reach the file.
	std::optional<LogSession> logs;
	// Set once a player's log session runs: from then on a fatal error ends in the crash report below.
	bool reportFatalErrors = false;
	try
	{
		const auto executableDirectory = Paths::GetExecutableDirectory();
		const auto player = ReadPlayerLaunch(executableDirectory / "RavenPlayer.ravenlaunch");
		const bool playerBuild = player.has_value();
		std::string game = playerBuild ? player->Game : std::string(GameBuild::DefaultGame);
		bool noWatch = playerBuild;
		std::filesystem::path userSettings;
		PresentationOptions presentation;
		ApplicationConfig config;
		for (int index = 1; index < argc; ++index)
		{
			const std::string_view option(argv[index]);
			if (ParsePresentationOption(option, argc, argv, index, presentation))
				continue;
			if (option == "--scene")
			{
				if (++index == argc || config.StartScene)
					throw std::invalid_argument("--scene expects one scene UUID");
				config.StartScene = AssetId::Parse(argv[index]);
			}
			else if (option == "--game")
			{
				if (++index == argc || playerBuild)
					throw std::invalid_argument(playerBuild ? "A player runs its packaged game" : "--game expects a game name");
				game = argv[index];
			}
			else if (option == "--no-watch")
				noWatch = true;
			// The language of the game's text for this run (docs/UIDesign.md, string tables).
			else if (option == "--language")
			{
				if (++index == argc || !config.Language.empty())
					throw std::invalid_argument("--language expects one language tag, such as ko or pt-BR");
				config.Language = argv[index];
			}
			// For automated checks and measurements: problems are logged but not drawn.
			else if (option == "--no-warning-panel")
				config.ShowWarningPanel = false;
			// The simulation seed (docs/GameServicesDesign.md, FD-48), for reproducing a run.
			else if (option == "--seed")
			{
				if (++index == argc)
					throw std::invalid_argument("--seed expects a whole number");
				config.SimulationSeed = ParseUnsigned(argv[index], "--seed", std::numeric_limits<std::uint64_t>::max());
			}
			// The determinism check (FD-48): `--determinism-check [ticks]`, 600 ticks by default.
			else if (option == "--determinism-check")
			{
				config.DeterminismTicks = 600;
				if (index + 1 < argc && std::string_view(argv[index + 1]).find_first_not_of("0123456789") == std::string_view::npos)
					config.DeterminismTicks = static_cast<std::uint32_t>(ParseUnsigned(argv[++index], "--determinism-check",
						std::numeric_limits<std::uint32_t>::max()));
				if (config.DeterminismTicks == 0)
					throw std::invalid_argument("--determinism-check expects at least one tick");
			}
			// The editor (docs/EditorDesign.md): development runs only, so in a player build these are the game's options
			// and nothing opens it (T2). `--edit-check [frames]` plays, stops and checks the edited world is unchanged.
			else if (option == "--edit" && !playerBuild)
				config.Editor = true;
			else if (option == "--edit-check" && !playerBuild)
			{
				config.Editor = true;
				config.EditCheckFrames = 300;
				if (index + 1 < argc && std::string_view(argv[index + 1]).find_first_not_of("0123456789") == std::string_view::npos)
					config.EditCheckFrames = static_cast<std::uint32_t>(ParseUnsigned(argv[++index], "--edit-check",
						std::numeric_limits<std::uint32_t>::max()));
				if (config.EditCheckFrames == 0)
					throw std::invalid_argument("--edit-check expects at least one frame");
			}
			else if (option == "--ui-probe" && !playerBuild)
				config.UiProbe = true;
			// A folder in place of the user's own Raven folder, so a test run's keys and recovery copies never reach
			// the developer's (scripts/Test-Editor.py; Windows reads that folder from the system, not the environment).
			else if (option == "--user-settings" && !playerBuild)
			{
				if (++index == argc)
					throw std::invalid_argument("--user-settings expects a folder");
				userSettings = std::filesystem::absolute(PathFromUtf8(argv[index]));
			}
			else if (option == "--view-rect" && !playerBuild)
			{
				if (index + 4 >= argc)
					throw std::invalid_argument("--view-rect expects <x> <y> <width> <height> in window points");
				const auto number = [&](const char* text)
				{
					return static_cast<std::uint32_t>(ParseUnsigned(text, "--view-rect", 1u << 16));
				};
				ViewRect rect;
				rect.X = number(argv[++index]);
				rect.Y = number(argv[++index]);
				rect.Width = number(argv[++index]);
				rect.Height = number(argv[++index]);
				if (rect.Width == 0 || rect.Height == 0)
					throw std::invalid_argument("--view-rect expects a width and height above zero");
				config.ProbeViewRect = rect;
			}
			// Anything else is the game's: `--orbit` becomes the option "orbit".
			else if (option.starts_with("--") && option.size() > 2)
				config.GameOptions.emplace_back(option.substr(2));
			else
				throw std::invalid_argument(std::string(Usage));
		}
		if (config.Editor && config.DeterminismTicks != 0)
			throw std::invalid_argument("--determinism-check runs the game without the editor; leave out --edit");

		// Development reads the game's source content and rebuilds its module on save; --no-watch
		// and players run the staged content and the built module as they are.
		const bool develop = GameBuild::Enabled && !noWatch;
		if (playerBuild)
			config.ContentRoot = executableDirectory / "Content";
		else if (develop)
			config.ContentRoot = std::filesystem::path(GameBuild::Root) / "Games" / game / "Content";
		else
			config.ContentRoot = executableDirectory / "Games" / game / "Content";
		if (!std::filesystem::is_regular_file(config.ContentRoot / "Project.ravenproject"))
			throw std::invalid_argument("Unknown game '" + game + "': no Project.ravenproject in " + PathToUtf8(config.ContentRoot));
		// Path concatenation reads the UTF-8 suffix on every OS.
		if (GameBuild::Enabled)
			config.GameModulePath = executableDirectory / (std::filesystem::path(game) += GameBuild::ModuleSuffix);
		config.AutoBuildGame = develop;
		config.WatchGameModule = !noWatch;
		config.WatchContent = develop;
		config.WatchShaders = develop;
		config.DeveloperInput = !playerBuild;
		ChooseFolders(config, player, game, executableDirectory, userSettings);
		// The determinism check runs the staged game unchanged, with a fixed seed and no user data, so
		// nothing outside the scene and its input differs between its two runs.
		if (config.DeterminismTicks != 0)
		{
			config.AutoBuildGame = config.WatchGameModule = config.WatchContent = config.WatchShaders = false;
			config.UserDataRoot.clear();
			config.UserSettingsRoot.clear();
			config.GameSettingsRoot.clear();
			if (!config.SimulationSeed)
				config.SimulationSeed = 1;
		}
		WindowDesc description;
		description.Title = playerBuild ? player->Title : "RavenEngine | " + game + (develop ? " | F5 reload" : "");
		ApplyPresentation(presentation, config, description);
		if (const char* trace = std::getenv("RAVEN_FRAME_TRACE"); trace && *trace)
			config.FrameTracePath = trace;
		// This run's log and crash reports go to the user-data folder (docs/ReleaseDesign.md, R1 and R2);
		// the determinism check has none. Players are told where a crash report is, so they can send it.
		LogSessionDesc session;
		session.Header = "RavenEngine, game " + game + (playerBuild ? " (player)" : develop ? " (development)" : " (staged)");
		if (!config.UserDataRoot.empty())
		{
			session.Folder = config.UserDataRoot / "Logs";
			session.CrashFolder = config.UserDataRoot / "Crashes";
		}
		session.ShowCrashMessage = playerBuild;
		logs.emplace(session);
		reportFatalErrors = playerBuild;
		Log(LogLevel::Info, "Game " + game + (develop ? ": edit Games/" + game + "/Source, the module rebuilds on save" :
			(noWatch ? ": watching disabled, using staged content" : "")));
		if (config.DeveloperInput)
			Log(LogLevel::Info, "Engine keys: F3 restart scene, F4 next scene, F5 reload game module, F7 render view, "
				"Shift+F7 quality, F8 pause, Shift+F8 restart play, Ctrl+F8 edit the scene (in the editor: stop playing), "
				"F9 step while paused, F10 colliders, Ctrl+F5 quick-save, Ctrl+F9 quick-load");
		Application app;
		app.Run(description, config);
		return 0;
	}
	catch (const std::exception& error)
	{
		Log(LogLevel::Error, error.what());
		return EndOnFatalError(reportFatalErrors);
	}
	catch (...)
	{
		Log(LogLevel::Error, "The engine stopped on an exception that is not a std::exception");
		return EndOnFatalError(reportFatalErrors);
	}
}
