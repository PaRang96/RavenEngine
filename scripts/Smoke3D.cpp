// The 3D smoke test (scripts/Test-Smoke3D.py): the Samples game on the engine session, its scene and module reloads,
// and the hierarchy edge cases (docs/DataModelDesign.md).

#include "Core/FixedGameplayStep.hpp"
#include "Core/GameSession.hpp"
#include "GameBuildConfig.hpp"
#include "Physics/PickWorld.hpp"
#include "Renderer/MaterialFile.hpp"
#include "SampleComponents.hpp"

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Platform/Input.hpp"
#include "Raven/Renderer/RenderWorld.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/FrameTime.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/GameModule.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/Platform/Window.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"
#include "Raven/Scene/ScenePicking.hpp"
#include "Raven/Scene/SceneSession.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
	using namespace Raven;
	using namespace std::chrono_literals;
	namespace fs = std::filesystem;

	// The smoke drives systems without input; mapped actions are always idle.
	// The smoke drives game systems without a physics world: every query misses.
	class NoPhysics final : public PhysicsQueries
	{
	public:
		std::optional<PhysicsHit> CastRay(Vec3, Vec3, float, std::uint32_t) const override { return std::nullopt; }
		std::optional<PhysicsHit> CastShape(const PhysicsShape&, Vec3, float, std::uint32_t) const override
		{
			return std::nullopt;
		}
		std::span<const ECS::Entity> Overlap(const PhysicsShape&, std::uint32_t) const override { return {}; }
		std::span<const ContactEvent> GetContacts() const noexcept override { return {}; }
	};

	class NoActions final : public InputActions
	{
	public:
		ActionSample Get(ActionId action) const noexcept override { return { action }; }
		void SetContextActive(std::string_view, bool) override {}
		bool IsContextActive(std::string_view) const noexcept override { return false; }
		void BeginListening() override {}
		void CancelListening() noexcept override {}
		bool IsListening() const noexcept override { return false; }
		std::optional<InputChord> TakeListened() noexcept override { return std::nullopt; }
		bool Rebind(std::string_view, std::string_view, std::size_t, const InputBinding&) override { return false; }
		void ResetBindings(std::string_view) override {}
		std::span<const InputBinding> GetBindings(std::string_view, std::string_view) const noexcept override { return {}; }
		std::string GetDisplayName(const InputChord&) const override { return {}; }
	};

	void Check(bool condition, const char* message)
	{
		if (!condition)
			throw std::runtime_error(message);
	}

	template<class T>
	T Read(SceneAccess scene, ECS::Entity entity)
	{
		T value;
		Check(scene.Read(entity, value), "Expected a live scene component");
		return value;
	}

	template<class Predicate>
	void WaitFor(Window& window, Predicate condition, const char* message)
	{
		const auto deadline = std::chrono::steady_clock::now() + 5s;
		do
		{
			window.PollEvents();
			if (condition())
				return;
			std::this_thread::sleep_for(10ms);
		} while (std::chrono::steady_clock::now() < deadline);
		throw std::runtime_error(message);
	}

	Vec3 Position(const Mat4& world)
	{
		return {world(0, 3), world(1, 3), world(2, 3)};
	}

	void CheckHierarchy(ECS::Registry& registry, AssetStore& assets)
	{
		Scene scene(registry, assets);
		Scene other(registry, assets);
		const auto root = scene.CreateEntity("root");
		const auto pivot = scene.CreateEntity("pivot");
		const auto child = scene.CreateEntity("child");
		const auto sibling = scene.CreateEntity("sibling");
		const auto foreign = other.CreateEntity("foreign");
		ECS::TransformComponent rootLocal, pivotLocal, childLocal, siblingLocal;
		rootLocal.Scale = {-2, 1.5f, .5f};
		pivotLocal.Rotation.Z = .7f;
		childLocal.Position = {1, 2, 3};
		siblingLocal.Position = {-4, 3, 2};
		Check(registry.Add(root, rootLocal) && registry.Add(pivot, pivotLocal) &&
			registry.Add(child, childLocal) && registry.Add(sibling, siblingLocal), "Could not prepare hierarchy");
		scene.SetParent(pivot, root);
		scene.SetParent(child, pivot);
		scene.SetParent(sibling, pivot);
		const auto expected = rootLocal.GetMatrix() * pivotLocal.GetMatrix() * childLocal.GetMatrix();
		const auto CheckWorld = [](const Mat4& actual, const Mat4& desired)
		{
			for (std::size_t row = 0; row < 4; ++row)
				for (std::size_t column = 0; column < 4; ++column)
					Check(std::abs(actual(row, column) - desired(row, column)) < .0001f,
						"Full affine ancestor composition changed");
		};
		CheckWorld(scene.GetWorldTransform(child), expected);
		const auto Cached = [&registry](ECS::Entity entity)
		{
			ECS::WorldTransformComponent world;
			Check(registry.Read(entity, world), "Expected a cached world transform");
			return world.World;
		};
		scene.UpdateWorldTransforms();
		CheckWorld(Cached(child), expected);
		CheckWorld(Cached(sibling), scene.GetWorldTransform(sibling));
		for (const float scale : { 1e-30f, 1e30f })
		{
			ECS::TransformComponent parentScale, childScale;
			parentScale.Scale.X = scale;
			childScale.Scale.X = 1 / scale;
			Check(registry.Write(root, parentScale) && registry.Write(pivot, parentScale) &&
				registry.Write(child, childScale), "Could not prepare scaled hierarchy");
			scene.UpdateWorldTransforms();
			const auto legacy = scene.GetWorldTransform(child);
			const auto current = Cached(child);
			Check(legacy(0, 0) != 0 && current(0, 0) == legacy(0, 0),
				"An intermediate scale lost the representable world transform");
		}
		Check(registry.Write(root, rootLocal) && registry.Write(pivot, pivotLocal) &&
			registry.Write(child, childLocal), "Could not restore hierarchy");
		const auto RejectParent = [&](ECS::Entity entity, ECS::Entity parent)
		{
			try { scene.SetParent(entity, parent); }
			catch (const std::invalid_argument&) { return; }
			throw std::runtime_error("Invalid parent was accepted");
		};
		RejectParent(root, child);
		RejectParent(child, foreign);
		Check(scene.GetParent(root).IsNull() && scene.GetParent(child) == pivot,
			"Rejected reparent changed the hierarchy");
		scene.SetParent(child);
		const auto detached = Position(scene.GetWorldTransform(child));
		Check(detached.X == 1 && detached.Y == 2 && detached.Z == 3, "Detach changed local position");
		pivotLocal.Rotation.Z = -.3f;
		Check(registry.Write(pivot, pivotLocal), "Could not update parent rotation");
		scene.UpdateWorldTransforms();
		CheckWorld(Cached(child), childLocal.GetMatrix());
		CheckWorld(Cached(sibling), scene.GetWorldTransform(sibling));
		scene.SetParent(child, pivot);
		Check(registry.Destroy(root), "Could not externally destroy the root");
		const auto replacement = other.CreateEntity("replacement");
		Check(!scene.GetAccess().Owns(root) && !scene.GetAccess().Owns(replacement),
			"Stale or foreign handle was accepted");
		// Descendants of an externally destroyed root become detached roots below it (pre-M6
		// hardening, 2026-11-24), and the other scene's entity never receives a world from this scene.
		scene.UpdateWorldTransforms();
		CheckWorld(Cached(pivot), pivotLocal.GetMatrix());
		CheckWorld(Cached(child), pivotLocal.GetMatrix() * childLocal.GetMatrix());
		CheckWorld(Cached(sibling), scene.GetWorldTransform(sibling));
		CheckWorld(scene.GetWorldTransform(child), Cached(child));
		Check(!registry.Has<ECS::WorldTransformComponent>(replacement), "A foreign entity received a world transform");
		scene.DestroyEntity(root);
		Check(scene.GetEntities().empty() && !registry.IsAlive(child) && !registry.IsAlive(pivot) &&
			registry.IsAlive(replacement), "Cascade failed to remove owned descendants");
	}

	// The engine's Extract stage (Application.cpp, the render world's Sync), then one presented frame through the
	// session.
	void Render(Window& window, VulkanContext& renderer, GameSession& session, RenderWorld& world)
	{
		auto& scene = session.GetScene();
		const auto& catalog = session.GetCatalog();
		scene.UpdateWorldTransforms();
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
			const auto* shader = lease.GetMaterialShader();
			return shader ? renderer.UseMaterialShader(lease.GetId(), shader->Words, lease.GetRevision(),
				shader->VertexWords) : 0u;
		}, renderer.GetSpriteMesh());
		Check(world.GetObjectCount() > 0, "Expected live scene meshes");
		const InputState idle;
		WaitFor(window, [&] { return session.Render(renderer, world, idle); }, "No 3D frame presented");
	}

	ECS::Entity ActiveCamera(SceneAccess scene)
	{
		ECS::Entity camera;
		scene.View<const ECS::ActiveCameraComponent>().Each([&camera](ECS::Entity entity, const ECS::ActiveCameraComponent&)
		{
			camera = entity;
			return false;
		});
		Check(!camera.IsNull(), "The scene has no active camera");
		return camera;
	}

	void Run(const fs::path& scratch, const fs::path& editedModule)
	{
		const auto runtime = Paths::GetExecutableDirectory();
		const auto content = scratch / "Content";
		fs::copy(runtime / "Games" / "Samples" / "Content", content, fs::copy_options::recursive);
		const auto moduleName = fs::path(u8"Samples") += GameBuild::ModuleSuffix;
		const auto activeDll = scratch / moduleName;
		fs::copy_file(runtime / moduleName, activeDll);
		const auto originalDll = Files::ReadBinary(activeDll);
		const auto collectionFile = content / "Levels" / "Collection.ravenscene";
		const auto collectionBytes = Files::ReadBinary(collectionFile);
		// Encoding is deterministic: every tracked scene re-encodes to its own bytes.
		for (const auto& entry : fs::directory_iterator(content / "Levels"))
		{
			const auto bytes = Files::ReadBinary(entry.path(), std::size_t{ 1 } << 30);
			Check(SceneFile::Decode(bytes).Encode() == bytes, "A scene failed its binary round trip");
		}

		const auto window = Window::Create({"RavenEngine 3D smoke", 720, 480});
		VulkanContext renderer(*window);
		GameInstance instance;
		auto& registry = instance.GetRegistry();
		{
			SceneProject project(renderer, content);
			CheckHierarchy(registry, project.GetAssets());
		}
		RenderWorld world;
		// As a development host opens it: each load uses a copy, so the smoke can replace the DLL below. Without
		// automatic builds a module loads in place and stays locked (AA2-HR-05). The build watch this starts
		// follows the repository's Samples sources, which the smoke never edits.
		GameModule game(instance, activeDll, true);
		ApplicationConfig config;
		config.ContentRoot = content;
		config.WatchContent = true;
		GameSession session(renderer, instance, config);
		PickWorld picking;
		session.SetPicking(&picking);
		const auto scene = [&] { return session.GetScene().GetAccess(); };
		const InputState idle;
		NoActions actions;
		const NoPhysics physics;
		FixedGameplayStep stream;
		SimulationRandom random(1);
		// The smoke test draws no UI; declarations go nowhere.
		struct NoUi final : UI::Ui
		{
			void Begin(std::string_view, const UI::Style&) override {}
			void BeginKey(std::string_view, std::uint64_t, const UI::Style&) override {}
			void End() override {}
			void Text(std::string_view, std::string_view, const UI::Style&) override {}
			UI::Interaction Button(std::string_view, std::string_view, const UI::Style&) override { return {}; }
			UI::Interaction Toggle(std::string_view, std::string_view, bool&, const UI::Style&) override { return {}; }
			void Image(std::string_view, AssetRef<TextureAsset>, const UI::Style&) override {}
			UI::Interaction TextField(std::string_view, std::string&, const UI::Style&) override { return {}; }
			UI::Interaction DragNumber(std::string_view, double&, const UI::NumberFormat&, const UI::Style&) override
			{
				return {};
			}
			UI::Interaction Slider(std::string_view, double&, const UI::NumberFormat&, const UI::Style&) override
			{
				return {};
			}
			UI::Interaction Dropdown(std::string_view, std::size_t&, std::span<const std::string_view>, const UI::Style&) override
			{
				return {};
			}
			void BeginScroll(std::string_view, const UI::Style&) override {}
			UI::ListRange BeginList(std::string_view, std::size_t, float, const UI::Style&) override { return {}; }
			void BeginRow(std::size_t, const UI::Style&) override {}
			void OpenPopup(std::string_view) override {}
			bool BeginPopup(std::string_view, const UI::Style&) override { return false; }
			void ClosePopup() override {}
			std::string Localize(const UI::UiText&) const override { return {}; }
			void Focus(std::string_view) override {}
			bool IsCapturingInput() const noexcept override { return false; }
			bool IsRightToLeft() const noexcept override { return false; }
		} ui;
		const auto tick = [&](std::span<const PickHit> picks = {})
		{
			SystemContext context{ scene(), idle, actions, stream, FrameTime{ 0, .1 }, picks, physics,
				session.GetCommands(), session.GetServices(), random, ui };
			game.Update(context);
			session.ApplyCommands();
		};
		const auto attempt = [&]
		{
			const auto* state = scene().Single<Samples::AttemptComponent>();
			Check(state && scene().Count<Samples::AttemptComponent>() == 1, "Expected one scene-owned attempt");
			return *state;
		};
		const auto approach = [&](std::string_view target)
		{
			const auto camera = ActiveCamera(scene());
			auto pose = Read<ECS::TransformComponent>(scene(), camera);
			// The puzzle's authored camera is parented, while the collection camera is a root.
			pose.Position = pose.Position + Position(scene().GetWorldTransform(scene().Find(target))) -
				Position(scene().GetWorldTransform(camera));
			Check(scene().Write(camera, pose), "Could not move the scoped camera");
			tick();
		};
		const auto select = [&](const char* file)
		{
			for (std::size_t i = 0; i < 16; ++i)
			{
				if (session.GetSession().GetActiveDescription().SourcePath.filename() == file)
					return;
				Check(session.Advance(false, true), "Could not advance scene");
			}
			throw std::runtime_error("Project does not register the smoke scene");
		};
		const auto collect = [&](std::string_view id)
		{
			const auto entity = scene().Find(id);
			const auto origin = Position(scene().GetWorldTransform(ActiveCamera(scene())));
			const auto target = Position(scene().GetWorldTransform(entity));
			const auto hit = session.Pick({ origin, Normalize(target - origin) }, 100.0f);
			Check(hit && hit->Entity == entity, "A pickup could not be reached by mesh picking");
			tick(std::array<PickHit, 2>{ *hit, *hit });
			Check(Read<Samples::PickupComponent>(scene(), entity).Collected, "Picked mesh did not collect");
		};
		const auto pick = [&](std::string_view id)
		{
			return PickHit{ scene().Find(id), 1.0f };
		};

		select("Puzzle.ravenscene");
		Render(*window, renderer, session, world);
		approach("goal");
		Check(!attempt().Completed, "Puzzle completed with the gate closed");
		tick(std::array{ pick("switch-a"), pick("switch-b") });
		for (int frame = 0; frame < 30; ++frame)
			tick();
		Check(attempt().Completed && attempt().CompletionNotified, "Puzzle completion was not reported");
		Check(session.Advance(true) && !attempt().Completed, "Puzzle did not restart");

		select("Collection.ravenscene");
		Render(*window, renderer, session, world);
		const auto originalCamera = ActiveCamera(scene());
		const auto spawn = Read<ECS::TransformComponent>(scene(), originalCamera);
		approach("exit");
		Check(!attempt().Completed, "Collection completed without any pickups");
		Check(scene().Write(originalCamera, spawn), "Could not restore collection spawn");
		const auto foreign = registry.Create();
		Check(registry.Add(foreign, Samples::PickupComponent{}) && scene().Query<Samples::PickupComponent>().size() == 3 &&
			!scene().Owns(foreign), "Scene query included a foreign entity");
		collect("pickup-left");
		const auto left = scene().Find("pickup-left");
		const std::array badBytes{ std::byte{ 0 } };
		Files::WriteAtomic(collectionFile, badBytes);
		const auto settle = std::chrono::steady_clock::now() + 1500ms;
		while (std::chrono::steady_clock::now() < settle)
		{
			window->PollEvents();
			Check(!session.Advance(), "Malformed scene replaced the active world");
			std::this_thread::sleep_for(10ms);
		}
		Check(Read<Samples::PickupComponent>(scene(), left).Collected, "Bad scene save erased progress");
		collect("pickup-center");
		approach("exit");
		Check(!attempt().Completed, "Collection completed before its last pickup");
		Check(scene().Write(originalCamera, spawn), "Could not return for the last pickup");
		collect("pickup-right");
		approach("exit");
		Check(attempt().Completed && attempt().CompletionNotified, "Collection completion was not reported");

		Files::WriteAtomic(collectionFile, collectionBytes);
		WaitFor(*window, [&] { return session.Advance(); }, "Valid scene save did not recover");
		Check(!registry.IsAlive(left) && !attempt().Completed && scene().Query<Samples::PickupComponent>().size() == 3,
			"Replaced collection did not get a fresh attempt");
		collect("pickup-left");
		const auto retainedPickup = scene().Find("pickup-left");
		const auto retainedCamera = ActiveCamera(scene());
		Files::WriteAtomic(activeDll, Files::ReadBinary(editedModule));
		Check(game.Reload(), "Compatible gameplay edit was rejected");
		Check(scene().Find("pickup-left") == retainedPickup &&
			Read<Samples::PickupComponent>(scene(), retainedPickup).Collected &&
			ActiveCamera(scene()) == retainedCamera, "DLL reload lost identity or pickup progress");

		const auto generation = game.GetGeneration();
		Files::WriteAtomic(activeDll, badBytes);
		Check(!game.Reload() && game.GetGeneration() == generation, "Invalid game DLL replaced active code");
		collect("pickup-center");
		approach("exit");
		Check(attempt().Completed && !Read<Samples::PickupComponent>(scene(), scene().Find("pickup-right")).Collected,
			"Revised two-pickup rule was not active after rejecting the bad DLL");

		Files::WriteAtomic(activeDll, originalDll);
		Check(game.Reload(), "Could not restore the original game DLL");
		Check(session.Advance(true) && !attempt().Completed &&
			!Read<Samples::PickupComponent>(scene(), scene().Find("pickup-left")).Collected,
			"Collection restart did not clear runtime pickup state");
		Check(registry.Destroy(foreign), "Could not retire the unrelated entity");
		Render(*window, renderer, session, world);
	}
}

int main(int argc, char** argv)
{
	try
	{
		if (argc != 3)
			throw std::invalid_argument("Usage: Raven3DSmoke <empty-scratch-directory> <edited-game-dll>");
		Run(argv[1], argv[2]);
		std::cout << "3D smoke passed\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << "3D smoke failed: " << error.what() << '\n';
		return 1;
	}
}
