#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Renderer/CameraView.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Raven
{
	struct WindowDesc;

	// One game root (docs/DataModelDesign.md, FD-17): its content, its module and the options it
	// is started with. The engine owns the frame, the scene session and the render world.
	struct ApplicationConfig
	{
		// The game's content folder, holding Project.ravenproject. Relative paths use the
		// executable's directory.
		std::filesystem::path ContentRoot;
		// Empty runs without game code. Paths must name trusted local code.
		std::filesystem::path GameModulePath;
		bool AutoBuildGame = false;
		bool WatchGameModule = true;
		// Development: reload the project, scenes, meshes and textures, and every engine shader.
		bool WatchContent = false;
		bool WatchShaders = false;
		// Per-user data for this game (docs/GameServicesDesign.md, FD-33). Empty: no user data.
		std::filesystem::path UserDataRoot;
		// The user's own settings for every game, the engine's keys among them (docs/EditorDesign.md, section 3.3).
		// Development runs only; empty: none.
		std::filesystem::path UserSettingsRoot;
		// The game's folder under version control, for its editor settings. Empty: none (staged and player runs).
		std::filesystem::path GameSettingsRoot;
		// The derived-data store's folder (docs/CrowdsDesign.md, section 24), empty for none, and whether the session makes
		// and keeps entries there (development) or only reads the copy its packaged content ships.
		std::filesystem::path DerivedDataRoot;
		bool WriteDerivedData = false;
		// The simulation seed (docs/GameServicesDesign.md, FD-48): the random numbers and runtime entity
		// IDs of every scene start. Empty draws one from the OS per session.
		std::optional<std::uint64_t> SimulationSeed;
		// The engine's developer input context, its keys listed in Input/InputRouter.cpp (docs/InputProcessing.md,
		// item 8). Off in player builds.
		bool DeveloperInput = true;
		// The on-screen panel of recent warnings and errors. Automated checks and measurements turn it
		// off (`--no-warning-panel`) so a transient warning never enters a compared or measured image;
		// every problem is still logged.
		bool ShowWarningPanel = true;
		std::optional<AssetId> StartScene;
		// `--language <tag>`: the language of the game's text for this run, in place of the player's system languages
		// (docs/UIDesign.md, string tables). Empty picks from the system.
		std::string Language;
		// `--name` options the engine does not use itself, for GameServices::HasOption.
		std::vector<std::string> GameOptions;
		// Optional buffered timing capture, written after the run.
		std::filesystem::path FrameTracePath;
		RendererConfig Renderer;
		// `--hero-pixels <pixels>` (docs/CrowdsDesign.md, CR3): how tall on screen a character has a pose of its own, in
		// place of the engine's line; 0 gives every character one.
		std::optional<float> HeroPixels;
		// The graphics settings named on the command line (`--quality`, `--anti-aliasing`, `--sharpening` and the render
		// scale): for this run they win over the player's saved ones (docs/VisualQualityDesign.md, V10).
		bool QualityFromCommandLine = false;
		bool AntiAliasingFromCommandLine = false;
		bool SharpeningFromCommandLine = false;
		bool RenderScaleFromCommandLine = false;
		// The determinism check (docs/GameServicesDesign.md, FD-48): when nonzero, the host plays this
		// many fixed ticks of a scripted input lane, one tick per frame, restarts the scene with the same
		// seed, plays them again and compares a hash of the simulation after every tick. Run throws on
		// a mismatch, naming the first diverging tick.
		std::uint32_t DeterminismTicks = 0;
		// The editor (docs/EditorDesign.md): the start scene opens for editing, and F8 plays a copy of it. Development
		// runs only (`--edit`; T2).
		bool Editor = false;
		// The Play and Stop check (`--edit-check [frames]`, with Editor): play after a few frames, let the game run this
		// many frames, stop, and compare the edited world with its capture at Play. Run throws on a difference.
		std::uint32_t EditCheckFrames = 0;
		// The UI probe (`--ui-probe`, docs/EditorDesign.md, F3 and F4): the engine's widget test screen in the developer
		// overlay, with text fields for typing in any language. Development runs only.
		bool UiProbe = false;
		// The view-rectangle probe (`--view-rect <x> <y> <width> <height>`, docs/EditorDesign.md, F6): the scene is drawn
		// into this part of the window, in window points from its top-left corner, instead of all of it.
		std::optional<ViewRect> ProbeViewRect;
	};

	class Application
	{
	public:
		Application() = default;
		~Application() = default;

		RAVEN_API void Run(const WindowDesc& description, const ApplicationConfig& config);
	};
}
