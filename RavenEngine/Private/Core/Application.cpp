#include "Raven/Core/Application.hpp"
#include "Raven/Core/DataError.hpp"
#include "Core/DeterminismCheck.hpp"
#include "Core/DeveloperOverlay.hpp"
#include "Core/ReloadService.hpp"
#include "Core/FrameClock.hpp"
#include "Core/FrameTrace.hpp"
#include "Core/FixedGameplayStep.hpp"
#include "Core/GameSession.hpp"
#include "Core/Paths.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/UserData.hpp"
#include "Animation/Animators.hpp"
#include "Animation/Attachments.hpp"
#include "Animation/SkinnedMeshes.hpp"
#include "Core/AnimationPanel.hpp"
#include "Animation/JointView.hpp"
#include "Editor/EditorSession.hpp"
#include "Core/GraphicsSettingsFile.hpp"
#include "Input/InputBindingsFile.hpp"
#include "Input/InputRouter.hpp"
#include "Core/JobSystem.hpp"
#include "Core/LogHistory.hpp"
#include "Text/StringTables.hpp"
#include "Text/TextSystem.hpp"
#include "UI/UiContext.hpp"
#include "Core/UiProbe.hpp"
#include "Physics/PhysicsWorld.hpp"
#include "Physics/PickWorld.hpp"
#include "Scene/TransformInterpolator.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/GameModule.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Renderer/RenderWorld.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Renderer/RenderWorldState.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <iomanip>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <utility>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "Raven/Platform/Window.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"

namespace Raven
{
	namespace
	{
		// The recoverable boundary around each host update stage (docs/DataModelDesign.md, FD-06).
		// A data or I/O failure is logged and the frame continues with the stage's last good
		// state. Exhaustion, a broken invariant (std::logic_error) and non-standard exceptions
		// still end the process, because continuing would hide corruption. A stage that keeps
		// failing with the same message logs once, until it succeeds again.
		//
		// Render recovers only DataError, which is raised while the frame is gathered, before the
		// swapchain image is acquired. Any other failure there (device loss, a failure after
		// acquisition) would leave the image and its semaphore unconsumed, so it stays fatal.
		class StageBoundary
		{
		public:
			enum Stage : std::size_t { Prepare, Gameplay, PostUpdate, Extract, Render, Count };

			template<typename Function>
			bool Run(Stage stage, Function&& function)
			{
				try
				{
					function();
				}
				catch (const std::bad_alloc&)
				{
					throw;
				}
				catch (const std::logic_error&)
				{
					throw;
				}
				catch (const DataError& error)
				{
					return Fail(stage, error);
				}
				catch (const std::exception& error)
				{
					if (stage == Render)
						throw;
					return Fail(stage, error);
				}
				auto& state = m_States[stage];
				if (!state.Message.empty())
				{
					Log(LogLevel::Info, std::string(Names[stage]) + " recovered after " +
						std::to_string(state.Repeats + 1) + " failed frame(s)");
					state = {};
				}
				return true;
			}

		private:
			bool Fail(Stage stage, const std::exception& error)
			{
				auto& state = m_States[stage];
				if (state.Message != error.what())
				{
					state.Message = error.what();
					Log(LogLevel::Error, std::string(Names[stage]) + " failed; the frame continues with its last good state: " +
						state.Message);
				}
				else
					++state.Repeats;
				return false;
			}

			static constexpr const char* Names[Count]{ "Scene preparation", "Gameplay",
				"World transform update", "Render world sync", "Render" };
			struct State
			{
				std::string Message;
				std::uint64_t Repeats = 0;
			};
			State m_States[Count];
		};
	}

	void Application::Run(const WindowDesc& description, const ApplicationConfig& config)
	{
		if (!(config.Renderer.MaxFrameRate >= 0.0) || !std::isfinite(config.Renderer.MaxFrameRate))
			throw std::invalid_argument("MaxFrameRate must be zero or a positive finite rate");

		// The engine's shared compute workers (docs/JobSystemDesign.md); every user dies before them.
		JobSystem workers;
		// Engine content (shaders) stays beside the executable; the game's content is the session's.
		ApplicationPathsScope paths({});
		auto window = Window::Create(description);
		VulkanContext renderer(*window, config.Renderer);
		GameInstance instance;
		// Engine-owned mirror of the active scene's lit meshes; outlives the session and the module.
		RenderWorld renderWorld;
		StageBoundary boundary;
		std::unique_ptr<GameModule> game;
		if (!config.GameModulePath.empty())
			game = std::make_unique<GameModule>(instance, config.GameModulePath, config.AutoBuildGame);
		// The text stack (docs/UIDesign.md) and the UI contexts: the game's, which systems declare into, the editor's
		// (docs/EditorDesign.md, section 3.4) and the developer overlay's. Engine content beside the executable holds
		// the fonts and ICU data.
		Text::TextSystem text(renderer, workers, Paths::GetExecutableDirectory() / "Content");
		// The editor's and the developer overlay's text: English keys, formatted as messages, until the engine ships
		// its own tables. The game's tables come with the session (GameSession::SetUi).
		Text::StringTables engineStrings({}, "en", false);
		UI::UiContext gameUi(text);
		UI::UiContext editorUi(text);
		UI::UiContext developerUi(text);
		editorUi.SetStrings(&engineStrings);
		developerUi.SetStrings(&engineStrings);
		std::optional<UiProbe> uiProbe;
		if (config.UiProbe && config.DeveloperInput)
			uiProbe.emplace();
		UiPreview preview;
		// The session dies before the module, the render world, the renderer and the window.
		GameSession session(renderer, instance, config);
		session.SetUi(&text, &gameUi, &editorUi, &developerUi);
		session.SetWorkers(&workers);
		// The project's fixed-step rate, fixed for the session (docs/GameServicesDesign.md, FD-34).
		FixedGameplayStep gameplay(session.GetFixedStepRate());
		// Host-owned physics world of the active scene (FD-32). It dies before the registry it reads
		// and survives game module replacement.
		PhysicsWorld physics(session.GetPhysicsLimits(), &workers);
		session.SetPhysics(&physics);
		// Picking on Jolt against the static meshes as drawn (FD-34), synced only when a pick runs.
		PickWorld picking;
		session.SetPicking(&picking);
		// The editor (docs/EditorDesign.md): the scene session's world is edited, and Play runs a copy in a play world.
		// Declared after the physics world and the session, so the play world dies before both.
		std::optional<EditorSession> editor;
		if (config.Editor)
			editor.emplace(session, instance, physics, config.EditCheckFrames);
		std::vector<DebugLineVertex> debugLines;
		// The joint view's lines, drawn over the meshes (docs/SkeletalAnimationDesign.md, T14).
		// Characters' poses, sampled once a frame (docs/SkeletalAnimationDesign.md, A2).
		PoseStore poses;
		// The meshes those poses move, written into the render world (A3).
		SkinnedMeshes skins;
		// What they hold on their joints (docs/CharactersDesign.md, CH4).
		Attachments attachments;
		PoseTiers tiers;
		tiers.HeroPixels = config.HeroPixels.value_or(tiers.HeroPixels);
		std::vector<DebugLineVertex> jointLines;
		bool jointView = false;
		// Beside the joints, what the nearest characters play, and the skinned meshes' bounds (CH5).
		AnimationPanel animationPanel;
		PosedSkins viewedSkins;
		// The engine's records in user data and settings files, registered on the host's registry like the game's.
		instance.GetRegistry().Register<InputBindingRecord>();
		instance.GetRegistry().Register<GraphicsSettingsRecord>();
		instance.GetRegistry().Register<EditorGameSettings>();
		instance.GetRegistry().Register<EditorUserSettings>();
		// Per-user data (docs/GameServicesDesign.md, FD-33), kept by the host across module reloads.
		std::optional<UserDataService> userData;
		if (!config.UserDataRoot.empty())
		{
			userData.emplace(instance.GetRegistry(), config.UserDataRoot);
			userData->SetFormat(BindingsFile, UserDataFormat::Text);
			// Game saves are written after the frame, never inside a fixed step (AA2-GP-05).
			userData->SetDeferredSaves(true);
			session.SetUserData(&*userData);
			Log(LogLevel::Info, "User data folder: " + PathToUtf8(config.UserDataRoot));
		}
		// Saves user data on every exit, also while a fatal error unwinds. That is deliberate: FD-06
		// ends the process to avoid hiding corruption, but Save keeps a .bak, so at worst one file
		// is replaced by its backup. Declared after userData, so it runs before userData dies.
		struct SaveOnExit
		{
			std::optional<UserDataService>& Data;
			~SaveOnExit() { Save(); }
			void Save() noexcept
			{
				if (!Data)
					return;
				try
				{
					Data->SaveAll();
				}
				catch (const std::exception& error)
				{
					Log(LogLevel::Error, std::string("Saving user data on exit failed: ") + error.what());
				}
			}
		} saveOnExit{ userData };
		// The user's settings for every game and the game's editor settings (docs/EditorDesign.md, section 3.3).
		std::optional<UserDataService> userSettings;
		if (!config.UserSettingsRoot.empty())
		{
			userSettings.emplace(instance.GetRegistry(), config.UserSettingsRoot);
			userSettings->SetFormat(UserSettingsFile, UserDataFormat::Text);
			Log(LogLevel::Info, "User settings: " + PathToUtf8(userSettings->GetPath(UserSettingsFile)));
		}
		SaveOnExit saveSettingsOnExit{ userSettings };
		std::optional<UserDataService> gameSettings;
		if (!config.GameSettingsRoot.empty())
		{
			gameSettings.emplace(instance.GetRegistry(), config.GameSettingsRoot);
			gameSettings->SetFormat(GameSettingsFile, UserDataFormat::Text);
		}
		const auto readGameSettings = [&]
		{
			return gameSettings ? gameSettings->Get<EditorGameSettings>(GameSettingsFile) : EditorGameSettings{};
		};
		// The editor's settings and saving: recovery copies go to the user's own Raven folder, never into game content.
		const auto configureEditor = [&]
		{
			editor->SetGameSettings(readGameSettings());
			editor->SetSaving(&workers, userSettings ? config.UserSettingsRoot / "Recovery" : std::filesystem::path{},
				userSettings ? userSettings->Get<EditorUserSettings>(UserSettingsFile) : EditorUserSettings{});
		};
		if (editor)
			configureEditor();
		// Host-owned input mapping (docs/GameServicesDesign.md, FD-29); survives module reloads.
		// Saved bindings apply once the game's contexts exist, and changes are saved after the frame.
		InputRouter router(config.DeveloperInput);
		// The editor's keys, active while it edits; development runs only, like the developer context (T2).
		if (config.DeveloperInput)
			router.AddEngineContext(EditorInput::Context, EditorCommands::GetEditorActions(), false);
		// Two editor commands, or an editor command and a developer key, on one key: said whenever the keys change.
		const auto reportClashes = [&]
		{
			if (!config.DeveloperInput)
				return;
			for (const auto& clash : EditorCommands::FindClashes(router))
				Log(LogLevel::Warning, std::format("'{}' and '{}' share the key {}; give one of them another key",
					clash.First, clash.Second, router.GetDisplayName(clash.Chord)));
		};
		std::uint64_t routedGeneration = 0;
		bool bindingsLoaded = false;
		std::uint64_t savedBindings = 0;
		const auto syncGameInput = [&]
		{
			if (game && game->GetGeneration() != routedGeneration)
			{
				routedGeneration = game->GetGeneration();
				router.SetGame(game->GetInputContexts(), game->GetInputActions());
				// Record types may have changed with the module (FD-47).
				gameplay.DropRecords();
				// The module migrated the edit registry; the play world follows it.
				if (editor)
					editor->OnModuleActivated();
			}
			if (!bindingsLoaded && (userData || userSettings) && (!game || routedGeneration != 0))
			{
				bindingsLoaded = true;
				// Before F5 the game's file also kept the engine's keys: they apply once more, then move to the user's
				// file at the save below.
				bool move = false;
				if (userData)
				{
					LoadBindings(router, *userData, BindingsFile);
					const auto keys = userData->GetKeys(BindingsFile);
					move = userSettings && std::any_of(keys.begin(), keys.end(),
						[](const std::string& key) { return key.starts_with("Engine."); });
				}
				if (userSettings)
					LoadBindings(router, *userSettings, UserSettingsFile);
				savedBindings = router.GetBindingRevision() - (move ? 1u : 0u);
				reportClashes();
			}
		};
		const auto saveBindings = [&]
		{
			if (!bindingsLoaded || router.GetBindingRevision() == savedBindings)
				return;
			savedBindings = router.GetBindingRevision();
			if (userData)
			{
				StoreBindings(router, *userData, BindingsFile, BindingScope::Game);
				userData->Save(BindingsFile);
			}
			if (userSettings)
			{
				StoreBindings(router, *userSettings, UserSettingsFile, BindingScope::Engine);
				userSettings->Save(UserSettingsFile);
			}
			reportClashes();
		};
		FrameClock clock;
		// Render interpolation between fixed ticks (FD-34).
		TransformInterpolator interpolator;
		auto droppedReport = std::chrono::steady_clock::now();
		double droppedSeconds = 0.0;
		bool wasDrawable = false;
		std::vector<FrameSample> samples;
		if (!config.FrameTracePath.empty())
			samples.reserve(32768);
		GpuTimingPanel gpuTiming;

		// The system may end the process without unwinding, so what the exits above save is written now.
		window->SetSessionEndHandler([&]
		{
			Log(LogLevel::Info, "The system is ending the session: saving user data and unsaved edits");
			if (editor)
				editor->KeepEditsOnExit();
			saveOnExit.Save();
			saveSettingsOnExit.Save();
		});
		// The handler uses this function's locals, so it goes before they do.
		struct DropSessionEndHandler
		{
			Window& Target;
			~DropSessionEndHandler() { Target.SetSessionEndHandler({}); }
		} dropSessionEndHandler{ *window };

		DeterminismCheck determinism(config.DeterminismTicks);
		while (!window->ShouldClose() && !determinism.IsFinished() && !(editor && editor->IsCheckFinished()))
		{
			const auto frameStart = TraceClock::now();
			const auto jobsBefore = workers.GetFrameJobTime();
			// The frame trace and the GPU timing panel time every frame.
			ActiveFrameMetrics telemetry(samples.size() < samples.capacity() || gpuTiming.IsShown(), frameStart);
			auto* metrics = GetFrameMetrics();
			window->PollEvents();
			if (window->ShouldClose())
				break;
			if (game && config.WatchGameModule)
				game->Poll();
			syncGameInput();
			// The UI sees raw input first and withholds what it uses from gameplay (UIDesign.md section 2).
			// While the game listens for a key to bind, every key goes to the listener: the UI neither
			// withholds nor sees the keyboard, so Tab, Enter, Space and the arrows can be bound too.
			const bool listening = router.IsListening();
			const InputState& raw = determinism.IsActive() ? determinism.NextInput() : window->GetInputState();
			InputState routed = raw;
			// Each context withholds what it uses from those below it: the developer overlay, the editor, then the game.
			if (!listening)
			{
				developerUi.FilterInput(routed);
				editorUi.FilterInput(routed);
				gameUi.FilterInput(routed);
			}
			if (config.DeveloperInput)
				router.SetContextActive(EditorInput::Context, editor && !editor->IsPlaying());
			router.Route(routed);
			InputState editorInput = raw;
			developerUi.FilterInput(editorInput);
			InputState uiInput = editorInput;
			editorUi.FilterInput(uiInput);
			if (listening)
			{
				uiInput.Keys = {};
				std::erase_if(uiInput.Events, [](const InputEvent& event) { return event.Code.Device == InputDevice::Keyboard; });
			}
			// The game's view: raw input without what the developer and game contexts consumed.
			const InputState& input = router.GetGameInput();
			if (game && router.WasDeveloperPressed(DeveloperInput::ReloadGame))
			{
				game->Reload();
				syncGameInput();
			}

			const bool drawable = window->GetFramebufferState().IsDrawable();
			if (drawable)
			{
				FrameTime frameTime = clock.Tick();
				// The check plays exactly one fixed tick per frame, whatever the frame took.
				if (determinism.IsActive())
					frameTime.DeltaSeconds = gameplay.GetStepSeconds();
				bool replaced = false;
				// The UI preview mode: F6 steps through the game's entries and back to playing.
				const auto previewEntries = game ? game->GetPreviewNames() : std::vector<std::string>{};
				if (router.WasDeveloperPressed(DeveloperInput::PreviewNext))
				{
					preview.Entry = preview.Entry + 1 < static_cast<int>(previewEntries.size()) ? preview.Entry + 1 : -1;
					if (preview.Entry >= 0)
						Log(LogLevel::Info, std::format("UI preview: {} ({}/{})", previewEntries[static_cast<std::size_t>(preview.Entry)],
							preview.Entry + 1, previewEntries.size()));
					else
						Log(LogLevel::Info, previewEntries.empty() ? "UI preview: the game registers no entries" : "UI preview off");
				}
				if (preview.Entry >= static_cast<int>(previewEntries.size()))
					preview.Entry = -1;
				if (router.WasDeveloperPressed(DeveloperInput::PreviewScale))
					preview.Scale = (preview.Scale + 1) % std::size(UiPreview::Scales);
				if (router.WasDeveloperPressed(DeveloperInput::PreviewDirection))
					preview.RightToLeft = !preview.RightToLeft;
				if (router.WasDeveloperPressed(DeveloperInput::PreviewPseudo))
					preview.Pseudo = !preview.Pseudo;
				const bool previewing = preview.Entry >= 0;
				{
					const auto framebuffer = window->GetFramebufferState();
					const float dpi = window->GetContentScale();
					gameUi.SetRightToLeft(preview.RightToLeft);
					gameUi.SetPseudoLocalized(preview.Pseudo);
					gameUi.BeginFrame(uiInput, static_cast<float>(framebuffer.Width), static_cast<float>(framebuffer.Height),
						dpi * UiPreview::Scales[preview.Scale]);
					editorUi.BeginFrame(editorInput, static_cast<float>(framebuffer.Width), static_cast<float>(framebuffer.Height), dpi);
					developerUi.BeginFrame(raw, static_cast<float>(framebuffer.Width), static_cast<float>(framebuffer.Height), dpi);
				}
				DeveloperRequests requests{
					router.WasDeveloperPressed(DeveloperInput::RestartScene) || determinism.TakeRestart(),
					router.WasDeveloperPressed(DeveloperInput::NextScene),
					router.WasDeveloperPressed(DeveloperInput::CycleRenderView),
					router.WasDeveloperPressed(DeveloperInput::CycleQuality),
					router.WasDeveloperPressed(DeveloperInput::TogglePlay),
					router.WasDeveloperPressed(DeveloperInput::RestartPlay),
					router.WasDeveloperPressed(DeveloperInput::StopPlay) };
				if (router.WasDeveloperPressed(DeveloperInput::ToggleGpuTiming))
					gpuTiming.Toggle();
				if (router.WasDeveloperPressed(DeveloperInput::ToggleColliders))
				{
					physics.SetColliderView(!physics.IsColliderViewEnabled());
					Log(LogLevel::Info, physics.IsColliderViewEnabled() ? "Collider view on" : "Collider view off");
				}
				if (router.WasDeveloperPressed(DeveloperInput::ToggleJoints))
				{
					jointView = !jointView;
					Log(LogLevel::Info, jointView ? "Joint view on" : "Joint view off");
				}
				// Stop (Ctrl+F8) in a development run without the editor opens it, on the scene as its file holds it
				// (docs/EditorDesign.md, F5): the game's changes to the running scene are never edited or saved.
				if (!editor && config.DeveloperInput && requests.StopPlay && !determinism.IsActive())
				{
					editor.emplace(session, instance, physics);
					configureEditor();
					requests.StopPlay = false;
					requests.RestartScene = true;
				}
				// F9 while paused runs one fixed step: game systems, then physics (FD-32). The edited world never runs one.
				const bool stepOnce = (router.WasDeveloperPressed(DeveloperInput::StepFixed) ||
					(editor && editor->GetCommands().TakeStep())) && !(editor && !editor->IsPlaying());
				// The developer quick-save (FD-33) works between frames, on the latest tick.
				const bool quickSave = router.WasDeveloperPressed(DeveloperInput::QuickSave);
				// A snapshot of play never replaces the edited world: with the editor it loads only while playing.
				bool quickLoad = router.WasDeveloperPressed(DeveloperInput::QuickLoad);
				if (quickLoad && editor && !editor->IsPlaying())
				{
					quickLoad = false;
					Log(LogLevel::Info, "Quick-load works while playing; F8 plays");
				}
				std::optional<std::uint64_t> restoredTick;
				// The editor switched between the edited and the play world: each keeps its own render and pick world.
				bool switched = false;
				boundary.Run(StageBoundary::Prepare, [&]
				{
					auto sessionRequests = requests;
					if (editor)
					{
						// Editor commands from their keys, before the world changes this frame (section 3.8).
						editor->GetCommands().Update(router, sessionRequests);
						switched = editor->Prepare(sessionRequests);
					}
					replaced = session.Prepare(sessionRequests, frameTime);
					if (!replaced && quickSave)
						session.QuickSave(gameplay.GetTick());
					if (!replaced && quickLoad)
					{
						restoredTick = session.QuickLoad();
						replaced = restoredTick.has_value();
					}
				});
				if (metrics)
				{
					metrics->GameGeneration = game ? game->GetGeneration() : 0;
					metrics->DeltaSeconds = frameTime.DeltaSeconds;
					metrics->SceneReplaced = replaced || switched;
				}
				FrameSection gameplayTime(metrics ? &metrics->Gameplay : nullptr);
				// Game phases run only while the session plays (docs/DataModelDesign.md, FD-12).
				// Deferred structural changes apply after each fixed step and after Update (FD-14).
				// Each fixed step: game systems, their commands, then physics (FD-32).
				const auto runStep = [&]
				{
					const FrameTime step = gameplay.GetStepTime();
					gameplay.BeginStep();
					interpolator.BeforeStep(session.GetScene(), &workers);
					physics.SetFixedPhase(true);
					if (game)
					{
						ActionView actions(router, gameplay.GetActions(), true);
						auto context = session.MakeContext(SystemPhase::FixedUpdate, gameplay.GetInput(), actions, gameplay, step);
						game->FixedUpdate(context);
					}
					physics.SetFixedPhase(false);
					session.EndFixedStep();
					session.ApplyCommands();
					{
						FrameSection animationTime(metrics ? &metrics->AnimationStep : nullptr);
						attachments.Step(session.GetScene(), session.GetRegistry(), &workers, true);
					}
					{
						FrameSection physicsTime(metrics ? &metrics->Physics : nullptr);
						physics.Step(session.GetScene(), session.GetRegistry(), gameplay.GetStepSeconds());
					}
					// Animators after physics, so a clip the step's systems started plays from this tick (T9).
					{
						FrameSection animationTime(metrics ? &metrics->AnimationStep : nullptr);
						StepAnimators(session.GetScene(), session.GetRegistry(),
							static_cast<float>(gameplay.GetStepSeconds()), &workers, &session.GetCatalog(), &session.GetAnimationEvents());
						attachments.Step(session.GetScene(), session.GetRegistry(), &workers);
					}
					if (jointView)
						animationPanel.Collect(session.GetAnimationEvents());
					gameplay.ConsumeStep();
					if (determinism.IsActive())
						determinism.AfterStep(session.GetScene(), session.GetRegistry());
				};
				const bool played = boundary.Run(StageBoundary::Gameplay, [&]
				{
					if (replaced)
					{
						physics.Clear();
						if (auto* active = session.GetPicking())
							active->Clear();
					}
					if (replaced || switched || !wasDrawable || !session.IsPlaying() || previewing)
					{
						gameplay.Reset();
						interpolator.Snap();
						if (replaced || switched)
						{
							determinism.OnRestart();
							clock.ResetDelta();
							gameplay.RestartTicks(restoredTick.value_or(0));
							interpolator.Clear();
							animationPanel.Clear();
						}
						else if (stepOnce && !session.IsPlaying())
						{
							gameplay.BeginFrame(input, router.GetGameActions(), gameplay.GetStepSeconds());
							if (gameplay.HasStep())
							{
								runStep();
								interpolator.AfterSteps(session.GetScene());
								interpolator.Snap();
								Log(LogLevel::Info, std::format("Stepped one fixed step ({} physics bodies)",
									physics.GetStats().Bodies));
							}
							gameplay.Reset();
						}
					}
					else
					{
						// Controllers run before the steps, so their records reach this frame's
						// first step (FD-47).
						if (game)
						{
							ActionView actions(router, router.GetGameActions());
							auto context = session.MakeContext(SystemPhase::Control, input, actions, gameplay, frameTime);
							game->Control(context);
						}
						// A game pause (a pause menu) stops the fixed steps and physics, not the frame.
						if (session.IsSimulationPaused())
						{
							gameplay.Reset();
							interpolator.Snap();
						}
						else
						{
							gameplay.BeginFrame(input, router.GetGameActions(), frameTime.DeltaSeconds);
							const bool stepped = gameplay.HasStep();
							// No tick runs on a scene the game has asked to leave: a scene request
							// drops the frame's remaining steps, and the next Prepare applies it.
							while (gameplay.HasStep() && !session.HasSceneRequest())
								runStep();
							if (session.HasSceneRequest())
								gameplay.Reset();
							if (stepped)
								interpolator.AfterSteps(session.GetScene(), &workers);
						}
					}
					if (game && session.IsPlaying() && !previewing)
					{
						ActionView actions(router, router.GetGameActions());
						auto context = session.MakeContext(SystemPhase::Update, input, actions, gameplay, frameTime);
						game->Update(context);
					}
					if (previewing)
						game->RunPreview(static_cast<std::size_t>(preview.Entry), gameUi);
					if (determinism.IsActive())
						determinism.FramePhase(session.GetCommands());
					session.ApplyCommands();
				});
				// A failed step is not retried: its remaining steps and recorded commands are dropped with it.
				if (!played)
				{
					gameplay.Reset();
					session.EndFixedStep();
					session.DropCommands();
				}
				gameplayTime.End();
				if (metrics)
				{
					metrics->BenchmarkPhase = session.GetTracePhase();
					const auto stats = physics.GetStats();
					metrics->PhysicsBodies = stats.Bodies;
					metrics->PhysicsActive = stats.ActiveBodies;
					metrics->PhysicsContacts = stats.Contacts;
				}

				// Engine PostUpdate and Extract: cached world transforms, then the render world.
				// Interpolated entities (FD-34) are drawn between their last two ticks, with what stands on them: the
				// render world places them on the GPU (docs/CrowdsDesign.md, section 18), and world transforms keep the
				// latest tick.
				bool drawnOnJoints = false;
				auto& activeRender = editor ? editor->GetRenderWorld(renderWorld) : renderWorld;
				// The scene view while editing (docs/EditorDesign.md, section 3.5): the editor's camera, the selection
				// and the marks the render world draws with.
				const bool editing = editor && !editor->IsPlaying();
				session.SetSkins(&activeRender.GetState().Skins);
				if (editing)
					editor->GetViewport().Update(router, routed, static_cast<float>(frameTime.DeltaSeconds), session,
						activeRender);
				{
					auto& scene = session.GetScene();
					FrameSection gather(metrics ? &metrics->SceneGather : nullptr);
					boundary.Run(StageBoundary::PostUpdate, [&]
					{
						{
							FrameSection transforms(metrics ? &metrics->WorldTransforms : nullptr);
							// Large depths run on the shared workers (docs/RenderingContentDesign.md, FD-27).
							scene.UpdateWorldTransforms(&workers);
						}
						FrameSection animation(metrics ? &metrics->Animation : nullptr);
						// Poses between the last two steps while the simulation runs, as interpolated transforms are
						// drawn; the last step's otherwise (T9, T10).
						const bool running = session.IsPlaying() && !session.IsSimulationPaused();
						const float lag = running ?
							static_cast<float>((1.0 - gameplay.GetAlpha()) * gameplay.GetStepSeconds()) : 0.0f;
						tiers.Hold = skins.GetHold();
						{
							// The preview's clips are in the animators only while they are sampled.
							struct GiveBack
							{
								AnimationPreview* Preview;
								ECS::Registry& Registry;
								~GiveBack()
								{
									if (Preview)
										Preview->Restore(Registry);
								}
							} giveBack{ editing ? &editor->GetAnimationPreview() : nullptr, session.GetRegistry() };
							if (editing)
								giveBack.Preview->Lend(scene, session.GetRegistry(), editor->GetViewport().GetSelection(),
									session.GetCatalog(), static_cast<float>(frameTime.DeltaSeconds));
							poses.Update(scene, session.GetRegistry(), &workers, lag, tiers, activeRender.GetState().Skins.View);
						}
						// What a character holds goes where the drawn pose has its joint.
						const auto drawn = attachments.Draw(scene, session.GetRegistry(), poses, &workers);
						drawnOnJoints = drawn.Moved;
						if (drawn.Placed)
							scene.UpdateWorldTransforms(&workers);
						skins.Update(scene, session.GetRegistry(), poses, activeRender.GetState().Skins, &workers);
					});
					activeRender.SetMotion(session.IsPlaying() && interpolator.GetCount() > 0 ? &interpolator : nullptr,
						static_cast<float>(gameplay.GetAlpha()));
					const auto held = attachments.GetHeld();
					activeRender.SetHeld(held.Entities, held.Joints, held.Revision);
					if (drawnOnJoints)
						activeRender.SetMovedUnstamped();
					boundary.Run(StageBoundary::Extract, [&] { session.Extract(activeRender, &workers); });
				}
				boundary.Run(StageBoundary::Render, [&]
				{
					DrawDeveloperOverlay(developerUi, preview, previewEntries, config.ShowWarningPanel, renderer.GetRenderView());
					if (uiProbe)
					{
						FrameSection probeTiming(metrics ? &metrics->EditorUi : nullptr);
						DrawUiProbe(editorUi, *uiProbe);
					}
					gpuTiming.Draw(developerUi);
					debugLines.clear();
					physics.DrawColliders(debugLines);
					jointLines.clear();
					if (jointView)
					{
						AddJointLines(session.GetScene(), poses, jointLines);
						viewedSkins.Read(activeRender.GetState().Skins);
						AddSkinBounds(session.GetScene(), viewedSkins, jointLines);
						animationPanel.Draw(developerUi, session.GetScene(), session.GetRegistry(), session.GetCatalog(),
							activeRender.GetState().Skins.View.Eye);
					}
					if (editing && editor->GetAnimationPreview().IsPlaying())
					{
						const auto& commands = editor->GetCommands();
						DrawPreviewLine(developerUi, editor->GetAnimationPreview().Describe(), std::format(
							"[{}] stop    [{}] previous clip    [{}] next clip", commands.DescribeKeys("Animation.Play"),
							commands.DescribeKeys("Animation.PreviousClip"), commands.DescribeKeys("Animation.NextClip")));
					}
					// The view rectangle: the whole window, or the probe's, in window points.
					if (config.ProbeViewRect)
					{
						const float scale = window->GetContentScale();
						const auto& rect = *config.ProbeViewRect;
						const auto pixels = [scale](std::uint32_t points)
						{
							return static_cast<std::uint32_t>(std::lround(static_cast<float>(points) * scale));
						};
						renderer.SetViewRect(ViewRect{ pixels(rect.X), pixels(rect.Y), pixels(rect.Width), pixels(rect.Height) });
					}
					if (editing)
						editor->GetViewport().AddDebugLines(debugLines, session.GetScene());
					const auto rendered = session.Render(renderer, activeRender, input, { debugLines, jointLines },
						editing ? &editor->GetViewport().GetViewBuilder() : nullptr);
					if (editing && rendered)
					{
						const auto framebuffer = window->GetFramebufferState();
						const auto [drawableWidth, drawableHeight] = renderer.GetDrawableSize();
						editor->GetViewport().AfterRender(*rendered, framebuffer.Width, framebuffer.Height, drawableWidth,
							drawableHeight, window->GetContentScale(), session);
					}
				});
				// The IME follows the focused text field's caret, and the pointer the element under it. A field that lost
				// focus mid-composition kept it, so the IME's copy goes before the next field can receive it.
				if (developerUi.DropsComposition() || editorUi.DropsComposition() || gameUi.DropsComposition())
					window->CancelComposition();
				const auto* textInput = developerUi.GetTextInput();
				textInput = textInput ? textInput : editorUi.GetTextInput();
				window->SetTextInput(textInput ? textInput : gameUi.GetTextInput());
				auto cursor = developerUi.GetCursorShape();
				cursor = cursor != CursorShape::Arrow ? cursor : editorUi.GetCursorShape();
				window->SetCursorShape(cursor != CursorShape::Arrow ? cursor : gameUi.GetCursorShape());
				// Runs whether or not Render succeeded, so drawn joints never stay authoritative.
				if (drawnOnJoints)
					boundary.Run(StageBoundary::PostUpdate, [&]
					{
						attachments.Restore(session.GetScene(), session.GetRegistry(), &workers);
					});
			}
			else
			{
				gameplay.Reset();
				clock.ResetDelta();
			}
			wasDrawable = drawable;
			saveBindings();
			if (userData)
				userData->FlushSaves();
			// Dropped game time is reported at most once a second (FD-34).
			droppedSeconds += gameplay.TakeDroppedSeconds();
			if (droppedSeconds > 0.0 && std::chrono::steady_clock::now() - droppedReport >= std::chrono::seconds(1))
			{
				Log(LogLevel::Warning, std::format("Fixed step dropped {:.1f} ms of game time: frames took longer "
					"than the catch-up limit", droppedSeconds * 1000.0));
				droppedSeconds = 0.0;
				droppedReport = std::chrono::steady_clock::now();
			}
			if (metrics)
				metrics->Jobs = workers.GetFrameJobTime() - jobsBefore;
			if (metrics && samples.size() < samples.capacity())
				samples.push_back({ *metrics, TraceNanoseconds(TraceClock::now() - frameStart), drawable });
			if (metrics)
				gpuTiming.Add(*metrics, renderer.GetPassNames());

			// FIFO presentation paces drawable frames, so only an explicit cap sleeps for them.
			// A minimized window has nothing to present and is throttled to 30 frames per second.
			using Seconds = std::chrono::duration<double>;
			const double rate = drawable ? config.Renderer.MaxFrameRate : 30.0;
			if (rate > 0.0)
				std::this_thread::sleep_until(frameStart + std::chrono::duration_cast<TraceClock::duration>(Seconds(1.0 / rate)));
		}
		if (!config.FrameTracePath.empty())
		{
			WriteFrameTrace(config.FrameTracePath, samples);
			// Per-system host time beside the frame trace, accumulated across reloads.
			if (game)
				WriteSystemTrace(std::filesystem::path(config.FrameTracePath).replace_extension(".systems.csv"),
					game->GetSystemStats());
			// Every watched input's dependency record (docs/HotReloadDesign.md, H1 and H7).
			WriteReloadTrace(std::filesystem::path(config.FrameTracePath).replace_extension(".reloads.csv"));
		}
		if (determinism.IsActive())
			determinism.Report();
		if (editor)
			editor->Report();
	}
}
