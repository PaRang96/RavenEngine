#include "Core/GameSession.hpp"
#include "Animation/AnimationGraph.hpp"
#include "Core/PlayWorld.hpp"
#include "Core/GraphicsSettingsFile.hpp"
#include "Raven/Core/UserData.hpp"
#include "Renderer/SceneLightingBuild.hpp"
#include "Assets/AssetDependencies.hpp"
#include "Assets/DerivedData.hpp"
#include "Assets/AssetPath.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Renderer/Vulkan/VulkanTexture.hpp"
#include "Core/FrameTrace.hpp"
#include "Audio/SoundEvent.hpp"

#include "Physics/NoPhysics.hpp"
#include "Physics/PhysicsWorld.hpp"
#include "Physics/PickWorld.hpp"
#include "Platform/PlatformLocale.hpp"
#include "Text/StringTables.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/DecalComponent.hpp"
#include "Raven/Components/LightingComponent.hpp"
#include "Raven/Components/FogComponent.hpp"
#include "Raven/Components/LocalLightComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Renderer/LightUnits.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/FrameTime.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Platform/Input.hpp"
#include "Raven/Renderer/RenderWorld.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <random>
#include <stdexcept>
#include <utility>

namespace Raven
{
	namespace
	{
		// Scene restarts, quick-loads and StopSounds fade every sound out over 50 ms.
		constexpr float StopFadeSeconds = 0.05f;

		// Mixed into the simulation seed for runtime entity IDs (FD-48).
		constexpr std::uint64_t IdStreamSalt = 0xA5A5A5A5DEADBEEFull;

		std::filesystem::path ResolveContentRoot(const std::filesystem::path& root)
		{
			if (root.empty())
				return Paths::GetContentPath();
			return root.is_absolute() ? root : Paths::GetExecutableDirectory() / root;
		}

		// Leases every asset the file references, so a scene that names a missing or broken file is rejected
		// before it replaces the active one, and drawing never loads synchronously. The start scene has no
		// active one to keep, so there a broken asset is logged once and skipped instead (FD-06). Every asset is
		// started on the workers first, so they load side by side, then taken in order; then the same for what they
		// bring with them: a sound event's clips, an animation graph's clips, a material's shader and textures.
		void LeaseAssets(const SceneFile& file, Scene& scene, AssetStore& store, const AssetCatalog& catalog, bool skipBroken)
		{
			struct Reference
			{
				AssetId Id;
				AssetKind Kind;
			};
			std::vector<Reference> named, brought;
			std::vector<AssetLease> started;
			const auto startAll = [&](const std::vector<Reference>& references)
			{
				started.clear();
				for (const auto& reference : references)
					if (auto lease = store.Prefetch(catalog, reference.Id, reference.Kind); lease.GetKind() != AssetKind::Unknown)
						started.push_back(std::move(lease));
			};
			const auto use = [&](const Reference& reference)
			{
				return skipBroken ? scene.TryUseAssetNow(catalog, reference.Id, reference.Kind)
					: &scene.UseAsset(catalog, reference.Id, reference.Kind);
			};
			const auto bring = [&](AssetId id, AssetKind kind) { brought.push_back({ id, kind }); };
			ForEachAssetRef(file, [&](AssetId id, AssetKind kind) { named.push_back({ id, kind }); });
			startAll(named);
			for (const auto& reference : named)
			{
				const auto* lease = use(reference);
				if (reference.Kind == AssetKind::Sound && lease && lease->GetSoundEvent())
					ExpandSoundClips(*lease->GetSoundEvent(), bring);
				if (reference.Kind == AssetKind::AnimationGraph && lease && lease->GetAnimationGraph())
					ExpandGraphClips(*lease->GetAnimationGraph(), bring);
				if (reference.Kind == AssetKind::Material && lease && lease->GetMaterial())
					ExpandMaterialDependencies(*lease->GetMaterial(), bring);
			}
			startAll(brought);
			for (const auto& reference : brought)
				use(reference);
		}
	}

	GameSession::GameSession(VulkanContext& renderer, GameInstance& game, const ApplicationConfig& config, JobSystem* workers)
		: m_Renderer(renderer),
		  m_Game(game),
		  m_Options(config.GameOptions),
		  m_LanguageOption(config.Language),
		  m_WatchContent(config.WatchContent),
		  m_QualityFromCommandLine(config.QualityFromCommandLine),
		  m_AntiAliasingFromCommandLine(config.AntiAliasingFromCommandLine),
		  m_SharpeningFromCommandLine(config.SharpeningFromCommandLine),
		  m_RenderScaleFromCommandLine(config.RenderScaleFromCommandLine),
		  m_DerivedData(config.DerivedDataRoot.empty() ? nullptr : std::make_unique<DerivedDataStore>(config.DerivedDataRoot,
			  config.WriteDerivedData, config.WriteDerivedData ? DevelopmentUnusedDays() : 0)),
		  m_Project(renderer, ResolveContentRoot(config.ContentRoot), config.WatchContent, config.WatchContent,
			  config.WatchContent, AssetServices{ workers, m_DerivedData.get() }),
		  m_Session(std::make_unique<SceneSession>(m_Project,
			  [this](std::span<const std::byte> bytes, const std::filesystem::path&, const AssetCatalog& catalog)
			  {
				  if (!IsSceneFile(bytes))
					  throw std::runtime_error("not a scene file; convert it with RavenSceneTool");
				  return BuildScene(SceneFile::Decode(bytes), m_Game.GetRegistry(), catalog, m_LoadingStartScene);
			  }, config.StartScene)),
		  m_Commands(m_Session->GetActive()),
		  m_Parallel(workers)
	{
		m_LoadingStartScene = false;
		// The game's starting graphics settings replace the engine's; the command line keeps its fields, and the
		// player's saved settings replace both when the user data arrives (SetUserData).
		if (const auto& defaults = m_Project.GetSettings().GraphicsDefaults)
		{
			const auto settings = KeepCommandLine(*defaults);
			if (settings != m_Renderer.GetGraphicsSettings())
				m_Renderer.SetGraphicsSettings(settings);
		}
		if (config.WatchShaders)
			renderer.WatchShaders();
		if (config.SimulationSeed)
			m_SimulationSeed = *config.SimulationSeed;
		else
			m_SimulationSeed = SeedFromOs();
		Log(LogLevel::Info, std::format("Simulation seed {}", m_SimulationSeed));
		StartSimulation();
	}

	GameSession::~GameSession()
	{
		if (m_Ui)
			m_Ui->SetStrings(nullptr);
		if (!m_MaskTexture.IsNull())
			m_Renderer.ReleaseTexture(m_MaskTexture);
	}

	Scene& GameSession::GetScene() const noexcept
	{
		return m_Play ? *m_Play->Active : m_Session->GetActive();
	}

	ECS::Registry& GameSession::GetRegistry() const noexcept
	{
		return m_Play ? m_Play->Registry : m_Game.GetRegistry();
	}

	Scene& GameSession::GetEditScene() const noexcept
	{
		return m_Session->GetActive();
	}

	PickWorld* GameSession::GetPicking() const noexcept
	{
		return m_Play ? &m_Play->Picking : m_Picking;
	}

	const SceneDescription& GameSession::GetActiveDescription() const noexcept
	{
		return m_Play ? m_Play->Description : m_Session->GetActiveDescription();
	}

	std::unique_ptr<Scene> GameSession::BuildScene(const SceneFile& file, ECS::Registry& registry, const AssetCatalog& catalog,
		bool skipBroken)
	{
		auto scene = std::make_unique<Scene>(registry, m_Project.GetAssets());
		// Leased first, so a missing or broken asset fails before the costly instantiation.
		LeaseAssets(file, *scene, m_Project.GetAssets(), catalog, skipBroken);
		InstantiateScene(file, *scene);
		return scene;
	}

	void GameSession::SetPlayWorld(PlayWorld* world)
	{
		m_Play = world;
		m_Playing = world != nullptr;
		m_Skins = nullptr;
		// A scene request or a game pause belongs to the world that made it.
		m_SceneRequest.reset();
		m_Transition = SceneTransition::Idle;
		m_SimulationPaused = false;
		OnWorldReplaced();
		StartSimulation();
	}

	const AssetCatalog& GameSession::GetCatalog() const noexcept
	{
		return m_Project.GetCatalog();
	}

	bool GameSession::Prepare(const DeveloperRequests& requests, const FrameTime& time)
	{
		if (m_Strings)
			m_Strings->Update();
		if (requests.RestartPlay && !m_Playing)
		{
			m_Playing = true;
			Log(LogLevel::Info, "Play restarted");
		}
		else if (requests.TogglePlay)
		{
			m_Playing = !m_Playing;
			Log(LogLevel::Info, m_Playing ? "Play resumed" : "Play paused: game systems do not run");
		}
		// Cycles the lit-mesh debug views (docs/HotReloadDesign.md, H3).
		if (requests.CycleRenderView)
		{
			constexpr std::array<std::pair<RenderView, const char*>, 17> views{ {
				{ RenderView::Shaded, "shaded" }, { RenderView::Unlit, "unlit" },
				{ RenderView::Normals, "normals" }, { RenderView::Wireframe, "wireframe" },
				{ RenderView::ShadowCascades, "shadow cascades" }, { RenderView::AmbientOcclusion, "ambient occlusion" },
				{ RenderView::Roughness, "roughness" }, { RenderView::Metallic, "metallic" },
				{ RenderView::Overdraw, "overdraw" }, { RenderView::Voxels, "voxels" },
				{ RenderView::Probes, "probes" }, { RenderView::Reflections, "reflections" },
				{ RenderView::Indirect, "indirect light" }, { RenderView::WithoutGlobalIllumination, "without GI" },
				{ RenderView::ProbeAge, "probe age" }, { RenderView::Lods, "LODs" },
				{ RenderView::ProbeStates, "probe states" } } };
			auto index = static_cast<std::size_t>(m_Renderer.GetRenderView());
			do
				index = (index + 1) % views.size();
			while (!m_Renderer.SetRenderView(views[index].first));
			Log(LogLevel::Info, std::string("Render view: ") + views[index].second);
		}
		// Cycles the quality tiers for testing (V10): the change is not saved.
		if (requests.CycleQuality)
		{
			auto settings = m_Renderer.GetGraphicsSettings();
			settings.Quality = settings.Quality == GraphicsQuality::High ? GraphicsQuality::Low :
				static_cast<GraphicsQuality>(static_cast<std::uint8_t>(settings.Quality) + 1);
			m_Renderer.SetGraphicsSettings(settings);
		}
		const bool replaced = Advance(requests.RestartScene || requests.RestartPlay, requests.NextScene);
		if (replaced)
			StartSimulation();
		// Picks of the presented frame reach the next update once; a replaced scene or the first
		// frame after a pause drops them.
		m_Picks.clear();
		if (!replaced && time.DeltaSeconds > 0)
			m_Picks.swap(m_PendingPicks);
		m_PendingPicks.clear();
		const auto reloaded = m_Project.GetAssets().ApplyReloads();
		if (reloaded.Mesh || reloaded.Texture)
			m_ReloadApplied = std::chrono::steady_clock::now();
		m_MeshReloadAwaitingPresent |= reloaded.Mesh;
		m_TextureReloadAwaitingPresent |= reloaded.Texture;
		return replaced;
	}

	bool GameSession::Advance(bool restart, bool next)
	{
		if (m_Play)
			return AdvancePlay(restart, next);
		bool replaced = false;
		// A developer key wins this frame; a game request then waits for the next one.
		if (restart || next || !m_SceneRequest)
			replaced = m_Session->Update(restart, next);
		else
		{
			const auto request = *std::exchange(m_SceneRequest, std::nullopt);
			using Kind = SceneRequest::Kind;
			replaced = request.Type == Kind::Scene ? m_Session->Load(request.Scene) :
				m_Session->Update(request.Type == Kind::Restart, request.Type == Kind::Next);
			m_Transition = replaced ? SceneTransition::Idle : SceneTransition::Failed;
		}
		if (!replaced)
			return false;
		OnWorldReplaced();
		return true;
	}

	bool GameSession::RestoreEditScene(std::span<const std::byte> bytes)
	{
		if (m_Play)
			throw std::logic_error("The edited world is restored only while editing");
		try
		{
			m_Session->RestoreSnapshot(bytes);
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, std::string("Cannot build the scene from its recovery copy; the world stays as it was: ") +
				error.what());
			return false;
		}
		OnWorldReplaced();
		return true;
	}

	void GameSession::OnWorldReplaced()
	{
		m_Commands.Reset(GetScene());
		m_Picks.clear();
		m_PendingPicks.clear();
		m_Audio.StopAll(StopFadeSeconds);
		m_CameraProblem.clear();
		m_CameraCut = true;
		m_PresentedView.reset();
		m_AnimationEvents.Events.clear();
		ClearScreenMask();
	}

	bool GameSession::AdvancePlay(bool restart, bool next)
	{
		// The edited world follows its scene and project files while the game plays; the play world never reloads
		// under the running game (docs/EditorDesign.md, section 3.7).
		m_Session->Update();
		using Kind = SceneRequest::Kind;
		std::optional<SceneRequest> request;
		if (restart || next)
			request = SceneRequest{ restart ? Kind::Restart : Kind::Next, {} };
		else
			request = std::exchange(m_SceneRequest, std::nullopt);
		if (!request)
			return false;
		const bool fromGame = !restart && !next;
		const auto& catalog = m_Project.GetCatalog();
		try
		{
			std::unique_ptr<Scene> scene;
			SceneDescription description;
			if (request->Type == Kind::Restart)
			{
				// A restart plays a fresh copy of the edited world, unsaved changes included.
				scene = BuildScene(CaptureScene(GetEditScene()), m_Play->Registry, catalog, true);
				description = m_Session->GetActiveDescription();
			}
			else
			{
				const auto wanted = request->Type == Kind::Scene ? request->Scene : m_Play->Description.Id;
				const auto scenes = m_Project.GetScenes();
				auto found = std::find_if(scenes.begin(), scenes.end(), [&](const SceneDescription& value)
				{
					return value.Id == wanted;
				});
				if (found == scenes.end())
					throw std::runtime_error("the project has no scene " + wanted.ToString());
				if (request->Type == Kind::Next)
					found = std::next(found) == scenes.end() ? scenes.begin() : std::next(found);
				description = *found;
				const auto bytes = Files::ReadBinary(ResolveAssetPath(m_Project.GetContentRoot(), description.SourcePath),
					std::size_t{ 1 } << 30);
				if (!IsSceneFile(bytes))
					throw std::runtime_error("not a scene file; convert it with RavenSceneTool");
				scene = BuildScene(SceneFile::Decode(bytes), m_Play->Registry, catalog, false);
			}
			m_Play->Active = std::move(scene);
			m_Play->Description = description;
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Warning, std::string("Cannot replace the play world; keeping it: ") + error.what());
			if (fromGame)
				m_Transition = SceneTransition::Failed;
			return false;
		}
		if (fromGame)
			m_Transition = SceneTransition::Idle;
		OnWorldReplaced();
		return true;
	}

	void GameSession::QuickSave(std::uint64_t tick)
	{
		const auto& scene = GetScene();
		const auto file = CaptureScene(scene);
		Snapshot snapshot;
		snapshot.Scene = GetActiveDescription().Id;
		snapshot.Bytes = file.Encode();
		snapshot.Random = m_Random.GetState();
		snapshot.Ids = scene.GetIdState();
		snapshot.Tick = tick;
		snapshot.Events = m_AnimationEvents.Events;
		snapshot.Entities = file.Entities.size();
		Log(LogLevel::Info, std::format("Quick-saved tick {} ({} entities, {:.1f} KB)", tick, snapshot.Entities,
			static_cast<double>(snapshot.Bytes.size()) / 1024.0));
		m_QuickSave = std::move(snapshot);
	}

	std::optional<std::uint64_t> GameSession::QuickLoad()
	{
		if (!m_QuickSave)
		{
			Log(LogLevel::Info, "No quick-save to load; Ctrl+F5 saves one");
			return std::nullopt;
		}
		if (m_QuickSave->Scene != GetActiveDescription().Id)
		{
			Log(LogLevel::Warning, "The quick-save belongs to another scene; open it first");
			return std::nullopt;
		}
		try
		{
			// While the editor plays, the snapshot replaces the play world only.
			if (m_Play)
				m_Play->Active = BuildScene(SceneFile::Decode(m_QuickSave->Bytes), m_Play->Registry, m_Project.GetCatalog(),
					false);
			else
				m_Session->RestoreSnapshot(m_QuickSave->Bytes);
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, std::string("Quick-load failed; the world stays as it was: ") + error.what());
			return std::nullopt;
		}
		m_Commands.Reset(GetScene());
		m_Picks.clear();
		m_PendingPicks.clear();
		m_Audio.StopAll(StopFadeSeconds);
		m_CameraProblem.clear();
		m_Random.SetState(m_QuickSave->Random);
		m_AnimationEvents.Events = m_QuickSave->Events;
		GetScene().SeedIds(m_QuickSave->Ids);
		Log(LogLevel::Info, std::format("Quick-loaded tick {} ({} entities)", m_QuickSave->Tick, m_QuickSave->Entities));
		return m_QuickSave->Tick;
	}

	void GameSession::SetScreenMask(const ScreenMask& mask)
	{
		const auto finite = [](float value) { return std::isfinite(value); };
		const auto unit = [](float value) { return std::isfinite(value) && value >= 0.0f && value <= 1.0f; };
		if (mask.Width == 0 || mask.Height == 0 || mask.Width > MaxScreenMaskSize || mask.Height > MaxScreenMaskSize)
			throw std::invalid_argument(std::format("A screen mask's grid must be 1 to {} values on each side", MaxScreenMaskSize));
		if (mask.Values.size() != std::size_t{ mask.Width } * mask.Height)
			throw std::invalid_argument("A screen mask needs Width x Height values");
		if (!finite(mask.MinX) || !finite(mask.MinY) || !finite(mask.SizeX) || !finite(mask.SizeY) || mask.SizeX <= 0.0f ||
			mask.SizeY <= 0.0f || !finite(1.0f / mask.SizeX) || !finite(1.0f / mask.SizeY))
			throw std::invalid_argument("A screen mask's rectangle must be finite, with a size above zero");
		if (!unit(mask.HiddenBrightness) || !unit(mask.HiddenSaturation))
			throw std::invalid_argument("A screen mask's hidden brightness and saturation must be 0 to 1");
		// A new grid size needs a new texture; the old one is released once frames in flight are done with it.
		if (m_MaskTexture.IsNull() || mask.Width != m_MaskWidth || mask.Height != m_MaskHeight)
		{
			if (!m_MaskTexture.IsNull())
				m_Renderer.ReleaseTexture(m_MaskTexture);
			m_MaskTexture = m_Renderer.CreateManagedTexture({ mask.Width, mask.Height, {}, TextureColorSpace::Linear },
				TextureUse::Engine);
			m_MaskWidth = mask.Width;
			m_MaskHeight = mask.Height;
		}
		// Textures take RGBA8 rows; each value fills a texel.
		m_MaskPixels.resize(mask.Values.size() * 4);
		for (std::size_t index = 0; index < mask.Values.size(); ++index)
			std::memset(m_MaskPixels.data() + index * 4, mask.Values[index], 4);
		m_MaskChanged = true;
		SceneMask scene;
		scene.MinX = mask.MinX;
		scene.MinY = mask.MinY;
		scene.InverseSizeX = 1.0f / mask.SizeX;
		scene.InverseSizeY = 1.0f / mask.SizeY;
		scene.HiddenBrightness = mask.HiddenBrightness;
		scene.HiddenSaturation = mask.HiddenSaturation;
		m_Mask = scene;
	}

	void GameSession::ClearScreenMask() noexcept
	{
		// The texture stays for the next mask of the same size.
		m_Mask.reset();
		m_MaskChanged = false;
	}

	void GameSession::SetSimulationPaused(bool paused) noexcept
	{
		if (paused != m_SimulationPaused)
		{
			// Logging may allocate; the pause applies either way.
			try
			{
				Log(LogLevel::Info, paused ? "Simulation paused by the game" : "Simulation resumed by the game");
			}
			catch (...)
			{
			}
		}
		m_SimulationPaused = paused;
	}

	void GameSession::RequestScene(AssetRef<SceneAsset> scene) noexcept
	{
		m_SceneRequest = SceneRequest{ SceneRequest::Kind::Scene, scene.Id };
		m_Transition = SceneTransition::Loading;
	}

	void GameSession::RequestNextScene() noexcept
	{
		m_SceneRequest = SceneRequest{ SceneRequest::Kind::Next, {} };
		m_Transition = SceneTransition::Loading;
	}

	void GameSession::RequestRestart() noexcept
	{
		m_SceneRequest = SceneRequest{ SceneRequest::Kind::Restart, {} };
		m_Transition = SceneTransition::Loading;
	}

	SceneTransition GameSession::GetSceneTransition() const noexcept
	{
		return m_Transition;
	}

	void GameSession::SetUserData(UserDataStore* store)
	{
		m_UserData = store;
		if (!store)
			return;
		store->SetFormat(GraphicsSettingsFile, UserDataFormat::Text);
		if (!store->Has<GraphicsSettingsRecord>(GraphicsSettingsFile))
			return;
		const auto saved = store->Get<GraphicsSettingsRecord>(GraphicsSettingsFile);
		const auto settings = KeepCommandLine({ saved.Quality, saved.Smoothing, saved.Sharpening, saved.RenderScale });
		// A value from a newer engine or a hand edit keeps the current setting.
		if (!settings.IsValid())
		{
			Log(LogLevel::Warning, "The saved graphics settings are not known values; keeping the current ones");
			return;
		}
		m_Renderer.SetGraphicsSettings(settings);
	}

	GraphicsSettings GameSession::KeepCommandLine(const GraphicsSettings& replacement) const noexcept
	{
		return KeepCommandLineSettings(m_Renderer.GetGraphicsSettings(), replacement, m_QualityFromCommandLine,
			m_AntiAliasingFromCommandLine, m_SharpeningFromCommandLine, m_RenderScaleFromCommandLine);
	}

	GraphicsSettings GameSession::GetGraphicsSettings() const noexcept
	{
		return m_Renderer.GetGraphicsSettings();
	}

	void GameSession::SetGraphicsSettings(const GraphicsSettings& settings)
	{
		if (!settings.IsValid())
			throw std::invalid_argument("Unknown graphics quality or anti-aliasing, a sharpening outside 0 to 1, or a "
				"render scale that is neither 0 (automatic) nor from 0.5 to 1");
		m_Renderer.SetGraphicsSettings(settings);
		if (m_UserData)
			m_UnsavedGraphics = settings;
	}

	void GameSession::SaveShownGraphics()
	{
		if (!m_UnsavedGraphics)
			return;
		const auto settings = *std::exchange(m_UnsavedGraphics, std::nullopt);
		// The renderer went back to the settings before, and said so.
		if (settings != m_Renderer.GetGraphicsSettings())
			return;
		GraphicsSettingsRecord record;
		record.Quality = settings.Quality;
		record.Smoothing = settings.Smoothing;
		record.Sharpening = settings.Sharpening;
		record.RenderScale = settings.RenderScale;
		try
		{
			m_UserData->Set(GraphicsSettingsFile, record);
			m_UserData->Save(GraphicsSettingsFile);
		}
		catch (const std::runtime_error& error)
		{
			// Rendering ends the process on an error, and a profile that cannot be written is not worth that.
			Log(LogLevel::Error, std::string("Cannot save the graphics settings: ") + error.what());
		}
	}

	UserDataStore& GameSession::GetUserData()
	{
		auto* store = FindUserData();
		if (!store)
			throw std::runtime_error("This host has no user data folder");
		return *store;
	}

	UserDataStore* GameSession::FindUserData() noexcept
	{
#if defined(RAVEN_DEVELOPMENT)
		// Per-player data must not feed the simulation, and a fixed step must not wait on files
		// (review amendment, AA2-GP-05 step 4).
		static bool reported = false;
		if (m_UserData && m_InFixedStep && !std::exchange(reported, true))
		{
			try
			{
				Log(LogLevel::Warning, "A fixed-step system reads user data; read and write it in Control or Update, "
					"and pass what the simulation needs through a component or a stream record");
			}
			catch (...)
			{
				// The report is advice; the data is still returned.
			}
		}
#endif
		return m_UserData;
	}

	void GameSession::EndFixedStep() noexcept
	{
		m_InFixedStep = false;
		GetScene().UseSimulationIds(false);
	}

	SystemContext GameSession::MakeContext(SystemPhase phase, const InputState& input, InputActions& actions,
		InputStream& stream, const FrameTime& time)
	{
		// Without a physics world (tools and smoke tests) every query misses.
		static const NoPhysics none;
		static const AnimationEvents noEvents;
		// Tools and smoke tests run without a UI, and fixed steps, which run a varying number of times per frame, get
		// none either: declarations go nowhere. One in a fixed step is reported once in development builds.
		struct NoUi final : UI::Ui
		{
			explicit NoUi(bool warns) noexcept : Warns(warns) {}
			void Report() noexcept
			{
#if defined(RAVEN_DEVELOPMENT)
				if (Warns && !std::exchange(Reported, true))
					try
					{
						Log(LogLevel::Warning, "A fixed-step system declared UI; declare UI in Control or Update");
					}
					catch (...)
					{
					}
#endif
			}
			void Begin(std::string_view, const UI::Style&) override { Report(); }
			void BeginKey(std::string_view, std::uint64_t, const UI::Style&) override { Report(); }
			void End() override {}
			void Text(std::string_view, std::string_view, const UI::Style&) override { Report(); }
			UI::Interaction Button(std::string_view, std::string_view, const UI::Style&) override { Report(); return {}; }
			UI::Interaction Toggle(std::string_view, std::string_view, bool&, const UI::Style&) override { Report(); return {}; }
			void Image(std::string_view, AssetRef<TextureAsset>, const UI::Style&) override { Report(); }
			UI::Interaction TextField(std::string_view, std::string&, const UI::Style&) override { Report(); return {}; }
			UI::Interaction DragNumber(std::string_view, double&, const UI::NumberFormat&, const UI::Style&) override
			{
				Report();
				return {};
			}
			UI::Interaction Slider(std::string_view, double&, const UI::NumberFormat&, const UI::Style&) override
			{
				Report();
				return {};
			}
			UI::Interaction Dropdown(std::string_view, std::size_t&, std::span<const std::string_view>, const UI::Style&) override
			{
				Report();
				return {};
			}
			void BeginScroll(std::string_view, const UI::Style&) override { Report(); }
			UI::ListRange BeginList(std::string_view, std::size_t, float, const UI::Style&) override { Report(); return {}; }
			void BeginRow(std::size_t, const UI::Style&) override { Report(); }
			void OpenPopup(std::string_view) override { Report(); }
			bool BeginPopup(std::string_view, const UI::Style&) override { Report(); return false; }
			void ClosePopup() override {}
			void Focus(std::string_view) override { Report(); }
			std::string Localize(const UI::UiText& text) const override { return std::string(text.Key); }
			bool IsCapturingInput() const noexcept override { return false; }
			bool IsRightToLeft() const noexcept override { return false; }
			const bool Warns;
			bool Reported = false;
		};
		static NoUi noUi(false);
		static NoUi fixedUi(true);
		auto& scene = GetScene();
		const bool fixed = phase == SystemPhase::FixedUpdate;
		const PhysicsQueries& physics = m_Physics ? static_cast<const PhysicsQueries&>(*m_Physics) : none;
		if (m_Physics)
			m_Physics->ReleaseQueryResults();
		m_InFixedStep = fixed;
		scene.UseSimulationIds(fixed);
		if (fixed)
			return SystemContext{ scene.GetAccess(), input, actions, stream, time, {}, physics, m_AnimationEvents,
				m_Commands, *this, m_Random, fixedUi, m_Parallel };
		UI::Ui& ui = m_Ui ? static_cast<UI::Ui&>(*m_Ui) : static_cast<UI::Ui&>(noUi);
		return SystemContext{ scene.GetAccess(), input, actions, stream, time, m_Picks,
			physics, noEvents, m_Commands, *this, m_PresentationRandom, ui, m_Parallel };
	}

	void GameSession::SetUi(Text::TextSystem* text, UI::UiContext* game, UI::UiContext* editor, UI::UiContext* developer)
	{
		m_Text = text;
		m_Ui = game;
		m_EditorUi = editor;
		m_DeveloperUi = developer;
		if (text && !m_Strings)
		{
			// The game's string tables, in the language `--language` names, else the first of the player's system
			// languages the game has a table for, else its source language.
			m_Strings = std::make_unique<Text::StringTables>(m_Project.GetContentRoot() / "Strings",
				m_Project.GetSettings().SourceLanguage, m_WatchContent);
			const auto system = Platform::GetPreferredLanguages();
			if (!m_LanguageOption.empty())
				m_Strings->SetLanguage(m_LanguageOption);
			else
				m_Strings->SetLanguage(m_Strings->PickLanguage(system));
			std::string systemText, tables;
			for (const auto& tag : system)
				systemText += (systemText.empty() ? "" : ", ") + tag;
			for (const auto& tag : m_Strings->GetLanguages())
				tables += (tables.empty() ? "" : ", ") + tag;
			Log(LogLevel::Info, std::format("Language {} ({}; system languages: {}; tables: {})", m_Strings->GetLanguage(),
				m_LanguageOption.empty() ? "from the system" : "from --language", systemText.empty() ? "none" : systemText,
				tables));
		}
		if (!m_Ui)
			return;
		m_Ui->SetStrings(m_Strings.get());
		// UI images use the active scene's texture leases, like sprites; a bad reference draws nothing, and
		// a texture loading in the background draws white until it arrives (FD-22).
		m_Ui->SetTextureResolver([this](const AssetId& id) -> std::optional<std::uint32_t>
		{
			auto& scene = GetScene();
			const auto* lease = scene.FindAsset(id);
			if (!lease || lease->GetKind() != AssetKind::Texture)
				lease = scene.TryUseAsset(m_Project.GetCatalog(), id, AssetKind::Texture);
			if (!lease || lease->GetLoadState() == AssetLoadState::Failed)
				return std::nullopt;
			return lease->IsReady() ? lease->GetTexture().GetBindlessIndex() : 0u;
		});
	}

	double GameSession::GetFixedStepRate() const noexcept
	{
		return m_Project.GetSettings().FixedStepRate;
	}

	const PhysicsLimits& GameSession::GetPhysicsLimits() const noexcept
	{
		return m_Project.GetSettings().Physics;
	}

	std::string GameSession::GetLanguage() const
	{
		return m_Strings ? m_Strings->GetLanguage() : m_Project.GetSettings().SourceLanguage;
	}

	std::vector<std::string> GameSession::GetLanguages() const
	{
		return m_Strings ? m_Strings->GetLanguages() : std::vector<std::string>{ m_Project.GetSettings().SourceLanguage };
	}

	void GameSession::SetLanguage(std::string_view language)
	{
		if (Text::NormalizeLanguageTag(language).empty())
			throw std::invalid_argument("\"" + std::string(language) + "\" is not a BCP 47 language tag");
		if (m_Strings && m_Strings->GetLanguage() != Text::NormalizeLanguageTag(language))
		{
			m_Strings->SetLanguage(language);
			Log(LogLevel::Info, "Language " + m_Strings->GetLanguage());
		}
	}

	void GameSession::StartSimulation() noexcept
	{
		m_Random.SetState(m_SimulationSeed);
		// A different stream for IDs, so drawing random numbers never shifts which IDs spawns get.
		GetScene().SeedIds(m_SimulationSeed ^ IdStreamSalt);
	}

	void GameSession::ApplyCommands()
	{
		m_Commands.Apply();
	}

	void GameSession::DropCommands() noexcept
	{
		const auto pending = m_Commands.GetPendingCount();
		m_Commands.Reset(GetScene());
		if (pending != 0)
			try
			{
				Log(LogLevel::Warning, std::format("Dropped {} scene command(s) recorded before the gameplay stage failed",
					pending));
			}
			catch (...)
			{
			}
	}

	SoundHandle GameSession::PlaySound(AssetRef<AudioAsset> sound, const SoundParams& params)
	{
		// The scene leased its sounds at load, through the store that resolves paths against the
		// game's content root; a reference it does not hold is a data error, logged once (FD-06).
		if (!sound.IsValid())
			return {};
		auto& scene = GetScene();
		const auto* lease = scene.FindAsset(sound.Id);
		if (!lease)
			lease = scene.TryUseAsset(m_Project.GetCatalog(), sound.Id, AssetKind::Audio);
		// A clip loading in the background is silent until it arrives (FD-22).
		return lease && lease->IsReady() ? m_Audio.Play(*lease, params) : SoundHandle{};
	}

	SoundHandle GameSession::PlaySound(AssetRef<SoundAsset> sound, const SoundOverrides& overrides)
	{
		if (!sound.IsValid())
			return {};
		auto& scene = GetScene();
		const auto& catalog = m_Project.GetCatalog();
		const auto* lease = scene.FindAsset(sound.Id);
		if (!lease)
			lease = scene.TryUseAsset(catalog, sound.Id, AssetKind::Sound);
		const auto* event = lease ? lease->GetSoundEvent() : nullptr;
		if (!event || event->Clips.empty())
			return {};
		std::uniform_int_distribution<std::size_t> pick(0, event->Clips.size() - 1);
		const auto clipId = event->Clips[pick(m_SoundRandom)];
		const auto* clip = scene.FindAsset(clipId);
		if (!clip)
			clip = scene.TryUseAsset(catalog, clipId, AssetKind::Audio);
		// The event, and then its clip, may still be loading in the background: silent until they arrive.
		if (!clip || !clip->IsReady())
			return {};
		const auto range = [this](float low, float high)
		{
			return low >= high ? low : std::uniform_real_distribution<float>(low, high)(m_SoundRandom);
		};
		SoundParams params = event->Defaults;
		params.Volume = range(event->VolumeMin, event->VolumeMax) * overrides.Volume;
		params.Pitch = range(event->PitchMin, event->PitchMax) * overrides.Pitch;
		params.Position = overrides.Position;
		return m_Audio.Play(*clip, params);
	}

	void GameSession::StopSounds() noexcept
	{
		m_Audio.StopAll(StopFadeSeconds);
	}

	bool GameSession::HasOption(std::string_view name) const noexcept
	{
		return std::find(m_Options.begin(), m_Options.end(), name) != m_Options.end();
	}

	std::optional<PickSurface> GameSession::Pick(const Ray& ray, float maxDistance, const PickSkip& skip)
	{
		if (!GetPicking())
			return std::nullopt;
		auto& scene = GetScene();
		// Normally a no-op: the frame's world pass already ran. Tools and tests may pick between frames.
		scene.UpdateWorldTransforms();
		// Only meshes the scene already leases can be hit; picking never loads an asset.
		const PickMeshResolver meshes = [&](AssetId id) -> PickMesh
		{
			const auto* lease = scene.FindAsset(id);
			if (!lease || lease->GetKind() != AssetKind::Mesh)
				return {};
			const auto* mesh = m_Renderer.ResolveMesh(lease->GetMesh());
			if (!mesh || !mesh->GetData())
				return {};
			const auto& data = mesh->GetData();
			return { data, data->PickVertices, data->PickIndices, data->PickSkin };
		};
		if (m_Skins)
			m_PosedSkins.Read(*m_Skins);
		return GetPicking()->Pick(scene, GetRegistry(), meshes, ray, maxDistance, skip, m_Skins ? &m_PosedSkins : nullptr);
	}

	ECS::Entity GameSession::GetSceneCamera()
	{
		return SelectCamera(GetScene().GetAccess());
	}

	std::optional<std::pair<Vec3, Vec3>> GameSession::GetMeshBounds(ECS::Entity entity)
	{
		auto& scene = GetScene();
		const auto* mesh = scene.FindComponent<ECS::StaticMeshComponent>(entity);
		const auto* lease = mesh && mesh->Mesh.IsValid() ? scene.FindAsset(mesh->Mesh.Id) : nullptr;
		const auto* drawn = lease && lease->GetKind() == AssetKind::Mesh ? m_Renderer.ResolveMesh(lease->GetMesh()) : nullptr;
		if (!drawn || !drawn->GetData())
			return std::nullopt;
		const auto& data = *drawn->GetData();
		auto local = data.LocalBounds;
		if (m_Skins)
		{
			m_PosedSkins.Read(*m_Skins);
			// The vertices' own box: the skin's is larger, and what rests on the ground by it would float.
			if (const auto* skin = m_PosedSkins.Find(entity); skin && Fits(data.PickSkin, skin->Matrices))
			{
				std::vector<Vec3> positions;
				SkinPositions(data.PickVertices, data.PickSkin, skin->Matrices, positions);
				Vec3 low = positions.front(), high = low;
				for (const auto& point : positions)
				{
					low = { std::min(low.X, point.X), std::min(low.Y, point.Y), std::min(low.Z, point.Z) };
					high = { std::max(high.X, point.X), std::max(high.Y, point.Y), std::max(high.Z, point.Z) };
				}
				local = { (low + high) * 0.5f, (high - low) * 0.5f };
			}
		}
		const auto world = scene.GetWorldTransform(entity);
		// The box around the eight corners of the local box, placed in the world.
		Vec3 minimum{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		Vec3 maximum = minimum * -1.0f;
		for (int corner = 0; corner < 8; ++corner)
		{
			const Vec3 offset{ (corner & 1) ? local.HalfExtent.X : -local.HalfExtent.X,
				(corner & 2) ? local.HalfExtent.Y : -local.HalfExtent.Y, (corner & 4) ? local.HalfExtent.Z : -local.HalfExtent.Z };
			const Vec3 point = local.Center + offset;
			const Vec4 placed = world * Vec4{ point.X, point.Y, point.Z, 1.0f };
			minimum = { std::min(minimum.X, placed.X), std::min(minimum.Y, placed.Y), std::min(minimum.Z, placed.Z) };
			maximum = { std::max(maximum.X, placed.X), std::max(maximum.Y, placed.Y), std::max(maximum.Z, placed.Z) };
		}
		return std::pair{ minimum, maximum };
	}

	void GameSession::ReportCamera(const std::string& message)
	{
		if (m_CameraProblem != message)
			Log(LogLevel::Warning, "No camera view: " + message);
		m_CameraProblem = message;
	}

	OverlayFrame GameSession::BuildOverlay()
	{
		// The game's UI, the editor's over it, then the developer overlay (docs/UIDesign.md, section 4;
		// docs/EditorDesign.md, section 3.8).
		auto* metrics = GetFrameMetrics();
		FrameSection timing(metrics ? &metrics->Ui : nullptr);
		m_Overlay.clear();
		if (m_Ui)
			m_Ui->EndFrame(m_Overlay);
		if (m_EditorUi)
		{
			FrameSection editorTiming(metrics ? &metrics->EditorUi : nullptr);
			m_EditorUi->EndFrame(m_Overlay);
		}
		if (m_DeveloperUi)
			m_DeveloperUi->EndFrame(m_Overlay);
		if (metrics)
			metrics->UiQuads = static_cast<std::uint32_t>(m_Overlay.size());
		m_OverlayUploads.clear();
		if (m_Text)
			for (const auto& upload : m_Text->TakeUploads())
				m_OverlayUploads.push_back(upload);
		// A changed screen mask (V8) goes up with the frame that first shows it.
		if (m_Mask && m_MaskChanged)
			m_OverlayUploads.push_back({ m_MaskTexture, 0, 0, m_MaskWidth, m_MaskHeight, m_MaskPixels });
		m_MaskChanged = false;
		return { m_Overlay, m_OverlayUploads };
	}

	void GameSession::SkipLight(ECS::Entity entity, const char* reason)
	{
		if (std::find(m_SkippedLights.begin(), m_SkippedLights.end(), entity) != m_SkippedLights.end())
			return;
		m_SkippedLights.push_back(entity);
		Log(LogLevel::Warning, reason);
	}

	void GameSession::ReportLightingProblem(std::string& last, const char* problem, const char* fallback)
	{
		if (!problem)
		{
			last.clear();
			return;
		}
		if (last != problem)
			Log(LogLevel::Warning, std::string("Scene lighting: ") + problem + "; " + fallback);
		last = problem;
	}

	// The engine tag names the camera; without one, the first camera of the scene is used.
	ECS::Entity GameSession::SelectCamera(const SceneAccess& access) const
	{
		ECS::Entity camera;
		access.View<const ECS::ActiveCameraComponent, const ECS::CameraComponent>().Each(
			[&camera](ECS::Entity entity, const ECS::ActiveCameraComponent&, const ECS::CameraComponent&)
			{
				camera = entity;
				return false;
			});
		if (camera.IsNull())
			access.View<const ECS::CameraComponent>().Each([&camera](ECS::Entity entity, const ECS::CameraComponent&)
			{
				camera = entity;
				return false;
			});
		return camera;
	}

	Mat4 GameSession::DrawnWorld(ECS::Entity entity, const Mat4& world) const noexcept
	{
		return m_Drawn ? m_Drawn->GetDrawnDelta(GetScene(), entity) * world : world;
	}

	// Spatial sounds are heard from the camera that draws the frame.
	void GameSession::UpdateListener(const SceneAccess& access, ECS::Entity camera)
	{
		if (const auto* view = camera.IsNull() ? nullptr : access.TryGet<const ECS::WorldTransformComponent>(camera))
		{
			const auto world = DrawnWorld(camera, view->World);
			m_Audio.SetListener({ world(0, 3), world(1, 3), world(2, 3) }, { world(0, 0), world(1, 0), world(2, 0) });
		}
		else
			m_Audio.ClearListener();
		m_Audio.Update();
	}

	// The camera's look; its grading table is a texture the scene leases (docs/VisualQualityDesign.md, V5).
	SceneLook GameSession::LookFor(const ECS::CameraComponent& lens)
	{
		SceneLook look = LookFromCamera(lens);
		if (lens.GradingTable.IsValid())
			if (const auto* table = GetScene().TryUseAsset(m_Project.GetCatalog(), lens.GradingTable.Id,
				AssetKind::Texture); table && table->IsReady())
				look.GradingTable = table->GetTexture().GetBindlessIndex();
		return look;
	}

	// Local lights where their entities are this frame (docs/VisualQualityDesign.md, V6); a light with a value no light
	// can have, or a transform it cannot use, is left out with one log line.
	void GameSession::GatherLocalLights(const SceneAccess& access)
	{
		m_LocalLights.clear();
		access.View<const ECS::LocalLightComponent, const ECS::WorldTransformComponent>().Each(
			[this](ECS::Entity entity, const ECS::LocalLightComponent& value, const ECS::WorldTransformComponent& transform)
			{
				if (const auto light = MakeLocalLight(value, DrawnWorld(entity, transform.World)))
					m_LocalLights.push_back(*light);
				else
					SkipLight(entity, light.error());
			});
	}

	// Decals where their entities are this frame (docs/VisualQualityDesign.md, V8). A decal with a value outside its
	// range or a box it cannot invert is left out with one log line; one whose picture is still loading waits for it.
	void GameSession::GatherDecals(const SceneAccess& access)
	{
		m_Decals.clear();
		access.View<const ECS::DecalComponent, const ECS::WorldTransformComponent>().Each(
			[this](ECS::Entity entity, const ECS::DecalComponent& value, const ECS::WorldTransformComponent& transform)
			{
				const auto unit = [](float number) { return std::isfinite(number) && number >= 0.0f && number <= 1.0f; };
				if (!unit(value.Color.X) || !unit(value.Color.Y) || !unit(value.Color.Z) || !unit(value.Color.W) ||
					!std::isfinite(value.EmissiveLuminance) || value.EmissiveLuminance < 0.0f ||
					value.EmissiveLuminance > LightLimits::MaxEmissiveLuminance)
				{
					SkipLight(entity, "A decal has a value outside its range (docs/LightingGuide.md); it is left out until "
						"the value is fixed");
					return;
				}
				// A box scaled to zero along any axis, or a non-finite one, covers nothing it can project onto.
				const auto world = DrawnWorld(entity, transform.World);
				Mat4 inverse;
				if (!TryNormalMatrix(world, inverse) || !std::isfinite(world(0, 3)) || !std::isfinite(world(1, 3)) ||
					!std::isfinite(world(2, 3)))
				{
					SkipLight(entity, "A decal has a collapsed or non-finite transform; it is left out until its transform "
						"is fixed");
					return;
				}
				Decal decal;
				if (value.Texture.IsValid())
				{
					const auto* picture = GetScene().TryUseAsset(m_Project.GetCatalog(), value.Texture.Id,
						AssetKind::Texture);
					if (!picture || !picture->IsReady())
						return;
					decal.Texture = picture->GetTexture().GetBindlessIndex();
				}
				decal.World = world;
				decal.Color = value.Color;
				decal.EmissiveLuminance = value.EmissiveLuminance;
				decal.SortOrder = value.SortOrder;
				m_Decals.push_back(decal);
			});
	}

	// The scene's height fog (docs/VisualQualityDesign.md, V7) in the renderer's terms; a fog with a value outside its
	// range is left out, reported once until it changes, and the rest of the lighting stays (docs/CodingRules.md,
	// rule 12).
	SceneFog GameSession::GatherFog(const SceneAccess& access)
	{
		SceneFog fog;
		access.View<const ECS::FogComponent>().Each([this, &fog](ECS::Entity, const ECS::FogComponent& value)
		{
			using namespace LightLimits;
			const auto valid = [](float number, float low, float high) { return std::isfinite(number) && number >= low && number <= high; };
			const bool albedo = valid(value.Albedo.X, 0.0f, 1.0f) && valid(value.Albedo.Y, 0.0f, 1.0f) &&
				valid(value.Albedo.Z, 0.0f, 1.0f);
			const char* problem = !valid(value.VisibilityMeters, MinFogVisibility, MaxFogVisibility) ?
				"its visibility must be 1 to 1,000,000 m" : !std::isfinite(value.BaseHeight) ? "its base height must be finite" :
				!valid(value.HalvingHeight, MinFogHalvingHeight, MaxFogHalvingHeight) ? "its halving height must be 0.1 to 100,000 m" :
				!albedo ? "each albedo channel must be 0 to 1" :
				!valid(value.SunScattering, 0.0f, MaxFogSunScattering) ? "its sun scattering must be 0 to 0.95" : nullptr;
			if (problem)
			{
				if (m_FogProblem != problem)
					Log(LogLevel::Warning, std::string("Scene fog ignored: ") + problem);
				m_FogProblem = problem;
				return false;
			}
			m_FogProblem.clear();
			// Visibility is where transmittance falls to 2%: extinction = -ln(0.02) / visibility.
			constexpr float ContrastThreshold = 3.912f;
			fog.Extinction = ContrastThreshold / value.VisibilityMeters;
			fog.HeightFalloff = 0.693147f / value.HalvingHeight;
			fog.BaseHeight = value.BaseHeight;
			fog.SunScattering = value.SunScattering;
			fog.Albedo = value.Albedo;
			return false;
		});
		return fog;
	}

	// The scene's first light, exposed and looked at by the camera that draws the frame (docs/VisualQualityDesign.md,
	// V-D), with its sky, local lights and fog.
	SceneLighting GameSession::BuildLighting(const SceneAccess& access, ECS::Entity camera)
	{
		const auto* lens = camera.IsNull() ? nullptr : access.TryGet<const ECS::CameraComponent>(camera);
		const float exposure = lens ? lens->ExposureEv100 : SceneLighting{}.ExposureEv100;
		SceneLighting lighting;
		lighting.ExposureEv100 = exposure;
		AssetId skyId;
		access.View<const ECS::LightingComponent>().Each([&lighting, &skyId, exposure](ECS::Entity,
			const ECS::LightingComponent& value)
		{
			lighting = value.GetLighting(exposure);
			skyId = value.Sky.Id;
			return false;
		});
		if (lens)
			lighting.Look = LookFor(*lens);
		GatherLocalLights(access);
		lighting.LocalLights = m_LocalLights;
		GatherDecals(access);
		lighting.Decals = m_Decals;
		if (m_Mask)
		{
			lighting.Mask = *m_Mask;
			lighting.Mask.Texture = m_Renderer.GetBindlessIndex(m_MaskTexture);
		}
		// A sky photograph is leased with the scene like any asset; it lights the frame once it has loaded
		// (docs/VisualQualityDesign.md, V4).
		if (skyId.IsValid())
		{
			lighting.UsesSkyImage = true;
			if (const auto* lease = GetScene().TryUseAsset(m_Project.GetCatalog(), skyId, AssetKind::Sky);
				lease && lease->IsReady())
				lighting.Sky = lease->GetSky();
		}
		// Authored lighting can hold any finite value (dump/apply). Each part is checked on its own and only a part
		// that is wrong falls back, reported once until its problem changes (FD-06; CQ2-RLOOK-18).
		const SceneLighting defaults;
		const char* sunProblem = lighting.FindSunAndSkyProblem();
		if (sunProblem)
		{
			lighting.Direction = defaults.Direction;
			lighting.SunIlluminance = defaults.SunIlluminance;
			lighting.SunTemperature = defaults.SunTemperature;
			lighting.SkyLuminance = defaults.SkyLuminance;
			lighting.SkyTemperature = defaults.SkyTemperature;
			lighting.Sky.reset();
			lighting.UsesSkyImage = false;
		}
		ReportLightingProblem(m_SunProblem, sunProblem, "the default sun and sky are used");
		const char* lookProblem = lighting.FindExposureProblem();
		if (!lookProblem)
			lookProblem = lighting.Look.FindProblem();
		if (lookProblem)
		{
			lighting.ExposureEv100 = defaults.ExposureEv100;
			lighting.Look = defaults.Look;
		}
		ReportLightingProblem(m_LookProblem, lookProblem, "the default exposure and look are used");
		lighting.Fog = GatherFog(access);
		return lighting;
	}

	void GameSession::Extract(RenderWorld& world, JobSystem* workers)
	{
		auto& scene = GetScene();
		const auto& catalog = GetCatalog();
		auto* metrics = GetFrameMetrics();
		world.Sync(scene, [&](AssetId id, AssetKind kind) -> const AssetLease*
		{
			return id.IsValid() ? scene.TryUseAsset(catalog, id, kind) : nullptr;
		}, [&](ECS::Entity, AssetRef<MeshAsset> mesh) -> MeshHandle
		{
			if (!mesh.IsValid())
				return {};
			const auto* lease = scene.TryUseAsset(catalog, mesh.Id, AssetKind::Mesh);
			return lease ? lease->GetMesh() : MeshHandle{};
		}, [&](const AssetLease& lease) -> std::uint32_t
		{
			// A material shader draws with its own pipeline (B0 contract 7).
			const auto* shader = lease.GetMaterialShader();
			return shader ? m_Renderer.UseMaterialShader(lease.GetId(), shader->Words, lease.GetRevision(),
				shader->VertexWords) : 0u;
		}, m_Renderer.GetSpriteMesh(), workers);
		if (metrics)
			metrics->Sprites = static_cast<std::uint32_t>(world.GetSpriteCount());
	}

	std::optional<VulkanContext::RenderedCameraView> GameSession::Render(VulkanContext& renderer, RenderWorld& world,
		const InputState& input, const DebugLineSet& debugLines, const VulkanContext::CameraViewBuilder* editorView)
	{
		auto& scene = GetScene();
		const auto access = scene.GetAccess();
		const auto camera = SelectCamera(access);
		m_Drawn = &world;
		struct Forget
		{
			const RenderWorld*& Drawn;
			~Forget() { Drawn = nullptr; }
		} forget{ m_Drawn };
		UpdateListener(access, camera);
		const auto lighting = BuildLighting(access, camera);
		const auto rendered = renderer.DrawFrame([&](std::uint32_t width, std::uint32_t height) -> std::optional<CameraView>
		{
			if (editorView)
				return (*editorView)(width, height);
			if (camera.IsNull())
			{
				ReportCamera("the scene has no camera");
				return std::nullopt;
			}
			try
			{
				auto view = scene.GetCameraView(camera, static_cast<float>(width) / static_cast<float>(height));
				// Seen from where the camera is drawn: view = inverse(delta * world) = view * inverse(delta).
				Mat4 back;
				if (const auto delta = world.GetDrawnDelta(scene, camera); TryInverseAffine(delta, back))
					view.View = view.View * back;
				view.Cut = m_CameraCut || camera != m_DrawnCamera;
				m_CameraProblem.clear();
				return view;
			}
			catch (const std::invalid_argument& error)
			{
				ReportCamera(error.what());
				return std::nullopt;
			}
		}, &world, lighting, debugLines, BuildOverlay());
		if (m_Text)
			m_Text->EndFrame(rendered.has_value());

		ReportPresentedReloads(rendered.has_value());
		if (!rendered)
			return std::nullopt;
		SaveShownGraphics();
		m_CameraCut = false;
		// Going back to the scene's camera from the editor's is a cut.
		m_DrawnCamera = editorView ? ECS::Entity{} : camera;
		if (!editorView)
			QueuePicks(scene, camera, input, *rendered);
		return rendered;
	}

	// The log lines that close an FBX or texture reload's timing, once its first frame is presented.
	void GameSession::ReportPresentedReloads(bool rendered)
	{
		if (!m_MeshReloadAwaitingPresent && !m_TextureReloadAwaitingPresent)
			return;
		const auto present = std::chrono::steady_clock::now();
		const std::chrono::duration<double, std::milli> frame = present - m_ReloadApplied;
		const auto clock = std::chrono::duration_cast<std::chrono::nanoseconds>(present.time_since_epoch()).count();
		if (!rendered)
			return;
		if (m_MeshReloadAwaitingPresent)
			Log(LogLevel::Info, std::format("FBX reload presented: frame {:.3f} ms, clock {} ns", frame.count(), clock));
		if (m_TextureReloadAwaitingPresent)
			Log(LogLevel::Info, std::format("Texture reload presented: frame {:.3f} ms, clock {} ns", frame.count(), clock));
		m_MeshReloadAwaitingPresent = m_TextureReloadAwaitingPresent = false;
	}

	// Presses and releases of the left and right buttons in the drawn frame pick through the camera that drew it, for the
	// next frame's systems.
	void GameSession::QueuePicks(Scene& scene, ECS::Entity camera, const InputState& input,
		const VulkanContext::RenderedCameraView& rendered)
	{
		const auto* lens = scene.FindComponent<ECS::CameraComponent>(camera);
		const auto& view = rendered.Camera;
		m_PresentedView = PresentedView{ view, rendered.Width, rendered.Height };
		const auto [drawableWidth, drawableHeight] = m_Renderer.GetDrawableSize();
		for (const InputEvent& press : input.Events)
		{
			const bool left = press.Code == InputCode::FromMouse(MouseButton::Left);
			if (!lens || (!left && press.Code != InputCode::FromMouse(MouseButton::Right)) ||
				(press.Transition != InputTransition::Pressed && press.Transition != InputTransition::Released))
				continue;
			// Presses outside the view rectangle (docs/EditorDesign.md, section 3.5) pick nothing.
			const auto point = FramebufferPointToView(press.X, press.Y, press.FramebufferWidth, press.FramebufferHeight,
				drawableWidth, drawableHeight, rendered.GetRect());
			if (!point)
				continue;
			const auto ray = ScreenPointToRay(view, rendered.Width, rendered.Height, point->X, point->Y);
			if (!ray)
				continue;
			const auto distance = RayDistanceToFarPlane(view, *ray, lens->FarPlane);
			if (!distance)
				continue;
			if (const auto picked = Pick(*ray, *distance))
			{
				// Games receive the hit without the editor's normal (AA2-GP-08 adds it in a contract batch).
				auto hit = static_cast<const PickHit&>(*picked);
				hit.Button = left ? MouseButton::Left : MouseButton::Right;
				hit.Released = press.Transition == InputTransition::Released;
				hit.ViewX = point->X;
				hit.ViewY = point->Y;
				m_PendingPicks.push_back(hit);
				const auto stats = GetPicking()->GetStats();
				Log(LogLevel::Info, std::format("Picked {} (pick sync {:.3f} ms, query {:.3f} ms, {} bodies)",
					scene.GetLogName(picked->Entity), static_cast<double>(stats.SyncNanoseconds) / 1e6,
					static_cast<double>(stats.QueryNanoseconds) / 1e6, stats.Bodies));
			}
		}
	}
}
