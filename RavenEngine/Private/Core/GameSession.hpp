#pragma once

#include "Animation/AnimationEvents.hpp"
#include "Physics/PickWorld.hpp"
#include "Renderer/PosedSkins.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"
#include "Audio/AudioPlayer.hpp"
#include "Raven/Core/Application.hpp"
#include "Raven/Core/GameSystems.hpp"
#include "Raven/Core/SimulationRandom.hpp"
#include "Raven/Renderer/CameraView.hpp"
#include "Raven/Renderer/DebugLines.hpp"
#include "Raven/Renderer/Overlay.hpp"
#include "Raven/Renderer/SceneLighting.hpp"
#include "Raven/Renderer/TextureHandle.hpp"
#include "Raven/Scene/SceneCommands.hpp"
#include "Raven/Scene/SceneProject.hpp"
#include "Raven/Scene/SceneSession.hpp"
#include "UI/UiContext.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	class GameInstance;
	class DerivedDataStore;
	class JobSystem;
	class PhysicsWorld;
	class RenderWorld;
	struct InputState;
	struct FrameTime;
	struct PlayWorld;
	struct SceneFile;

	// 64 bits from the OS, for the seeds that differ per session.
	inline std::uint64_t SeedFromOs()
	{
		std::random_device device;
		return (std::uint64_t{ device() } << 32) ^ device();
	}

	// Developer actions pressed this frame, from the engine's developer input context
	// (docs/GameServicesDesign.md, FD-29). Default bindings: F3, F4, F7, Shift+F7, F8 and Shift+F8.
	struct DeveloperRequests
	{
		bool RestartScene = false;
		bool NextScene = false;
		bool CycleRenderView = false;
		// Cycle the quality tiers for testing, without saving (V10; Shift+F7).
		bool CycleQuality = false;
		bool TogglePlay = false;
		// Restart the scene from its file and play (FD-32 iteration set). With the editor: play a fresh copy of the
		// edited world.
		bool RestartPlay = false;
		// With the editor: stop playing and return to the edited world (docs/EditorDesign.md, section 3.3; Ctrl+F8).
		bool StopPlay = false;
	};

	// The engine's play session for one game root (docs/DataModelDesign.md, FD-12, FD-17). It owns the
	// project, the scene session, the deferred commands and the services game systems call, and
	// draws the active scene: the entity tagged ActiveCameraComponent, the scene's lighting, its
	// lit meshes and sprites from the render world. Developer requests restart the scene, open
	// the next one, cycle the render view, and pause or resume play.
	class GameSession final : private GameServices
	{
	public:
		// The workers outlive the session; its assets, runtime-only ones included (docs/RenderingContentDesign.md, FD-22),
		// load on them from the start scene on.
		GameSession(VulkanContext& renderer, GameInstance& game, const ApplicationConfig& config, JobSystem* workers);
		~GameSession();
		GameSession(const GameSession&) = delete;
		GameSession& operator=(const GameSession&) = delete;

		// Before gameplay. True when a new scene replaced the active one.
		bool Prepare(const DeveloperRequests& requests, const FrameTime& time);
		// Restarts the scene, opens the next one, or applies pending scene and project edits.
		bool Advance(bool restart = false, bool next = false);
		// A game scene-flow request is pending: the frame's remaining fixed steps are skipped.
		bool HasSceneRequest() const noexcept { return m_SceneRequest.has_value(); }
		SceneSession& GetSession() noexcept { return *m_Session; }
		SceneCommands& GetCommands() noexcept { return m_Commands; }
		GameServices& GetServices() noexcept { return *this; }
		// True while game phases run.
		bool IsPlaying() const noexcept { return m_Playing; }
		// The active world: the editor's play world while it plays (SetPlayWorld), otherwise the scene session's.
		Scene& GetScene() const noexcept;
		ECS::Registry& GetRegistry() const noexcept;
		// The scene session's world, the one the editor edits; the same as GetScene without a play world.
		Scene& GetEditScene() const noexcept;
		// A scene of `file` in `registry`. Every asset it references is leased first, so a missing or broken one fails
		// before the costly instantiation; with skipBroken it is logged once and skipped instead (FD-06).
		std::unique_ptr<Scene> BuildScene(const SceneFile& file, ECS::Registry& registry, const AssetCatalog& catalog,
			bool skipBroken);
		// The editor's play world (docs/EditorDesign.md, section 3.1), or null to return to the edited world. Systems,
		// picking and drawing then use it, and the switch starts the world like a scene replacement: commands, picks,
		// sounds and the screen mask are dropped and the simulation streams are seeded again. Game phases run while a
		// play world is set and stop without one. The world must outlive its use here.
		void SetPlayWorld(PlayWorld* world);
		// Replaces the edited world with one built from scene bytes (the editor's recovery copy), while editing. False,
		// logged, when the bytes do not build; the world stays.
		bool RestoreEditScene(std::span<const std::byte> bytes);
		// The active world's pick world, or null without one.
		PickWorld* GetPicking() const noexcept;
		const AssetCatalog& GetCatalog() const noexcept;
		// The context for one phase (review amendment, AA2-GP-02/03); the previous phase's physics query results end with
		// it. A fixed step gets no picks, no
		// UI and the seeded random numbers, and the scene draws IDs from its simulation sequence until
		// EndFixedStep; Control and Update get the presented frame's picks, the live UI, and the
		// OS-seeded presentation random numbers and IDs.
		SystemContext MakeContext(SystemPhase phase, const InputState& input, InputActions& actions,
			InputStream& stream, const FrameTime& time);
		// After a fixed step's systems and commands: back to the presentation streams.
		void EndFixedStep() noexcept;
		// Applies deferred structural changes; called after each fixed step and after Update.
		void ApplyCommands();
		// After a failed Gameplay stage: drops what the failed systems recorded, so the buffer is
		// empty between frames (FD-14) and nothing reaches the next frame or a module activation.
		void DropCommands() noexcept;
		// The Extract stage: syncs the render world from the scene after the world pass (G1). Only new material keys
		// and reloaded material files resolve leases (B0 contract 6), and only new objects and changed mesh components
		// their mesh. A bad game-written texture samples white (bindless element 0), a bad material file falls back to
		// the inline values, and a bad mesh draws nothing (FD-06).
		void Extract(RenderWorld& world, JobSystem* workers);
		// The camera and view rectangle of the presented frame, or empty when none was presented. Left-button presses in
		// `input` (the game's view, after input contexts) are picked against it. With `editorView`, the editor's camera
		// (docs/EditorDesign.md, section 3.5) is drawn in place of the scene's, and the editor picks for itself.
		std::optional<VulkanContext::RenderedCameraView> Render(VulkanContext& renderer, RenderWorld& world,
			const InputState& input, const DebugLineSet& debugLines = {},
			const VulkanContext::CameraViewBuilder* editorView = nullptr);
		double GetTracePhase() const noexcept { return m_TracePhase; }
		// The project's fixed-step rate when the session started.
		double GetFixedStepRate() const noexcept;
		// The developer quick-save (docs/GameServicesDesign.md, FD-33): a snapshot of the live world,
		// its random numbers, ID sequence and fixed tick, kept in memory. Between frames only.
		void QuickSave(std::uint64_t tick);
		// Replaces the world with the snapshot and returns its tick; empty, with one log line, when
		// there is none, it belongs to another scene or it no longer loads.
		std::optional<std::uint64_t> QuickLoad();
		bool IsSimulationPaused() const noexcept override { return m_SimulationPaused; }
		// The host's user-data store; systems reach it through GameServices::GetUserData. The player's saved graphics
		// settings apply from it, except those the command line names (V10).
		void SetUserData(UserDataStore* store);
		// The host's physics world, which systems query through SystemContext::Physics.
		void SetPhysics(PhysicsWorld* physics) noexcept { m_Physics = physics; }
		// StepAnimators fills it; fixed steps' systems read it.
		AnimationEvents& GetAnimationEvents() noexcept { return m_AnimationEvents; }
		// The host's text stack and UI contexts (docs/UIDesign.md): the game's, which systems declare into,
		// and the developer overlay's. Without them, systems get a UI that draws nothing.
		void SetUi(Text::TextSystem* text, UI::UiContext* game, UI::UiContext* editor, UI::UiContext* developer);
		// The host's pick world (FD-34). Without one, nothing is picked.
		void SetPicking(PickWorld* picking) noexcept { m_Picking = picking; }
		// The skinned meshes of the active world as last drawn, for picks and bounds; null for none. They must outlive the
		// next SetSkins or SetPlayWorld.
		void SetSkins(const SkinFrame* skins) noexcept { m_Skins = skins; }
		// The closest mesh of the active scene along a ray, as drawn, within maxDistance, of an entity skip does not pass
		// through.
		std::optional<PickSurface> Pick(const Ray& ray, float maxDistance, const PickSkip& skip = {});
		// The camera the active scene draws with: the active one, or else the first; null without one.
		ECS::Entity GetSceneCamera();
		// The world box (minimum, maximum) around an entity's mesh as drawn, a character's in its pose, or none while the
		// mesh is not drawable.
		std::optional<std::pair<Vec3, Vec3>> GetMeshBounds(ECS::Entity entity);
		const PhysicsLimits& GetPhysicsLimits() const noexcept;

	private:
		SoundHandle PlaySound(AssetRef<AudioAsset> sound, const SoundParams& params) override;
		SoundHandle PlaySound(AssetRef<SoundAsset> sound, const SoundOverrides& overrides) override;
		void StopSound(SoundHandle sound, float fadeSeconds) noexcept override { m_Audio.Stop(sound, fadeSeconds); }
		void StopSounds() noexcept override;
		bool IsSoundPlaying(SoundHandle sound) const noexcept override { return m_Audio.IsPlaying(sound); }
		void SetSoundVolume(SoundHandle sound, float volume) noexcept override { m_Audio.SetVolume(sound, volume); }
		void SetSoundPitch(SoundHandle sound, float pitch) noexcept override { m_Audio.SetPitch(sound, pitch); }
		void SetSoundPosition(SoundHandle sound, Vec3 position) noexcept override { m_Audio.SetPosition(sound, position); }
		void SetBusVolume(AudioBus bus, float volume) noexcept override { m_Audio.SetBusVolume(bus, volume); }
		float GetBusVolume(AudioBus bus) const noexcept override { return m_Audio.GetBusVolume(bus); }
		bool HasOption(std::string_view name) const noexcept override;
		void SetTracePhase(double value) noexcept override { m_TracePhase = value; }
		UserDataStore& GetUserData() override;
		UserDataStore* FindUserData() noexcept override;
		void SetSimulationPaused(bool paused) noexcept override;
		void SetScreenMask(const ScreenMask& mask) override;
		void ClearScreenMask() noexcept override;
		void CutCamera() noexcept override { m_CameraCut = true; }
		std::optional<PresentedView> GetPresentedView() const noexcept override { return m_PresentedView; }
		GraphicsSettings GetGraphicsSettings() const noexcept override;
		void SetGraphicsSettings(const GraphicsSettings& settings) override;
		std::string GetLanguage() const override;
		std::vector<std::string> GetLanguages() const override;
		void SetLanguage(std::string_view language) override;
		void RequestScene(AssetRef<SceneAsset> scene) noexcept override;
		void RequestNextScene() noexcept override;
		void RequestRestart() noexcept override;
		SceneTransition GetSceneTransition() const noexcept override;

		OverlayFrame BuildOverlay();
		// What every replacement of the active world resets: commands, picks, sounds, the camera and the screen mask.
		void OnWorldReplaced();
		// Advance while the editor plays: the edited world still follows its files, and the play world is replaced only
		// by a restart, which copies the edited world again, or by the game's scene flow.
		bool AdvancePlay(bool restart, bool next);
		const SceneDescription& GetActiveDescription() const noexcept;
		void ReportCamera(const std::string& message);
		// The current settings with every field the command line did not name taken from `replacement`.
		GraphicsSettings KeepCommandLine(const GraphicsSettings& replacement) const noexcept;

		VulkanContext& m_Renderer;
		GameInstance& m_Game;
		std::vector<std::string> m_Options;
		// The game's string tables (docs/UIDesign.md), made with the text stack in SetUi; `--language` or empty.
		std::unique_ptr<Text::StringTables> m_Strings;
		std::string m_LanguageOption;
		bool m_WatchContent = false;
		// Graphics settings the command line names, which neither the project's defaults nor the saved ones replace
		// (V10).
		bool m_QualityFromCommandLine = false;
		bool m_AntiAliasingFromCommandLine = false;
		bool m_SharpeningFromCommandLine = false;
		bool m_RenderScaleFromCommandLine = false;
		// True while the start scene loads: a broken asset is skipped there instead of ending the start (FD-06).
		// Declared before m_Session, whose constructor loads that scene.
		bool m_LoadingStartScene = true;
		// Made meshes (docs/CrowdsDesign.md, section 24), as the config names them; declared before the project that
		// reads them.
		std::unique_ptr<DerivedDataStore> m_DerivedData;
		SceneProject m_Project;
		AudioPlayer m_Audio;
		std::unique_ptr<SceneSession> m_Session;
		SceneCommands m_Commands;
		std::vector<PickHit> m_Picks;
		std::vector<PickHit> m_PendingPicks;
		std::optional<PresentedView> m_PresentedView;
		std::string m_CameraProblem;
		// The next drawn view is a camera cut (V10): set by the game, a new scene or another camera entity, and
		// cleared once a frame is drawn. The camera the last drawn frame used.
		bool m_CameraCut = true;
		// The render world the frame draws, while Render runs.
		const RenderWorld* m_Drawn = nullptr;
		ECS::Entity m_DrawnCamera;
		// The last reported problem with the sun and sky, and with the camera's exposure and look: each part of
		// the lighting falls back alone and logs once until its problem changes (CQ2-RLOOK-18).
		std::string m_SunProblem;
		std::string m_LookProblem;
		void ReportLightingProblem(std::string& last, const char* problem, const char* fallback);
		// This frame's local lights, gathered from the scene (docs/VisualQualityDesign.md, V6).
		std::vector<LocalLight> m_LocalLights;
		// This frame's decals (V8).
		std::vector<Decal> m_Decals;
		// Lights and decals skipped for a bad value or transform, each logged once.
		std::vector<ECS::Entity> m_SkippedLights;
		void SkipLight(ECS::Entity entity, const char* reason);
		// The fog problem last reported, so a bad fog logs once until it changes (V7).
		std::string m_FogProblem;
		// The steps of Render (docs/CodingRules.md, rule 7).
		ECS::Entity SelectCamera(const SceneAccess& access) const;
		// Where the frame draws an entity whose world transform is `world`: moved with whatever it stands on that moves
		// between steps (docs/CrowdsDesign.md, section 18).
		Mat4 DrawnWorld(ECS::Entity entity, const Mat4& world) const noexcept;
		void UpdateListener(const SceneAccess& access, ECS::Entity camera);
		SceneLook LookFor(const ECS::CameraComponent& lens);
		void GatherLocalLights(const SceneAccess& access);
		void GatherDecals(const SceneAccess& access);
		SceneFog GatherFog(const SceneAccess& access);
		SceneLighting BuildLighting(const SceneAccess& access, ECS::Entity camera);
		void ReportPresentedReloads(bool rendered);
		// After a presented frame: the settings the game asked for reach the player's profile only now, so a choice this
		// GPU cannot build is never saved and applied again at the next start.
		void SaveShownGraphics();
		// rendered is the camera and view rectangle the frame was drawn with.
		void QueuePicks(Scene& scene, ECS::Entity camera, const InputState& input,
			const VulkanContext::RenderedCameraView& rendered);
		bool m_Playing = true;
		// The editor's play world while it plays; null otherwise.
		PlayWorld* m_Play = nullptr;
		double m_TracePhase = 0.0;
		UserDataStore* m_UserData = nullptr;
		// Asked for by the game and not yet shown (SaveShownGraphics).
		std::optional<GraphicsSettings> m_UnsavedGraphics;
		PhysicsWorld* m_Physics = nullptr;
		AnimationEvents m_AnimationEvents;
		PickWorld* m_Picking = nullptr;
		const SkinFrame* m_Skins = nullptr;
		PosedSkins m_PosedSkins;
		Text::TextSystem* m_Text = nullptr;
		UI::UiContext* m_Ui = nullptr;
		UI::UiContext* m_EditorUi = nullptr;
		UI::UiContext* m_DeveloperUi = nullptr;
		std::vector<OverlayQuad> m_Overlay;
		// The frame's texture uploads: the text's new glyphs and a changed screen mask.
		std::vector<OverlayTextureUpload> m_OverlayUploads;
		// The game's screen mask (V8): its grid texture, its values as RGBA8, whether they changed since the last frame,
		// and how the renderer reads it (its Texture element is filled in each frame).
		TextureHandle m_MaskTexture;
		std::uint32_t m_MaskWidth = 0;
		std::uint32_t m_MaskHeight = 0;
		std::vector<std::byte> m_MaskPixels;
		bool m_MaskChanged = false;
		std::optional<SceneMask> m_Mask;
		// Sound-event variations and ranges are presentation, never simulation: their own generator.
		std::minstd_rand m_SoundRandom{ std::random_device{}() };
		// Seeds the random numbers and runtime entity IDs whenever a scene starts (FD-48).
		std::uint64_t m_SimulationSeed = 0;
		SimulationRandom m_Random;
		// The shared workers lent to game systems (SystemContext::Parallel).
		ParallelWork m_Parallel;
		// Control and Update draw from this one, so cosmetic randomness never shifts the simulation.
		SimulationRandom m_PresentationRandom{ SeedFromOs() };
		// The phase whose systems are running, while one runs.
		bool m_InFixedStep = false;
		void StartSimulation() noexcept;
		struct Snapshot
		{
			AssetId Scene;
			std::vector<std::byte> Bytes;
			std::uint64_t Random = 0;
			std::uint64_t Ids = 0;
			std::uint64_t Tick = 0;
			// What the next step's systems were about to read.
			std::vector<AnimationEvent> Events;
			std::size_t Entities = 0;
		};
		std::optional<Snapshot> m_QuickSave;
		// The game's scene-flow request, applied by the next Prepare (the last request wins).
		struct SceneRequest
		{
			enum class Kind : std::uint8_t { Scene, Next, Restart } Type = Kind::Restart;
			AssetId Scene;
		};
		std::optional<SceneRequest> m_SceneRequest;
		SceneTransition m_Transition = SceneTransition::Idle;
		bool m_SimulationPaused = false;
		bool m_MeshReloadAwaitingPresent = false;
		bool m_TextureReloadAwaitingPresent = false;
		std::chrono::steady_clock::time_point m_ReloadApplied{};
	};
}
