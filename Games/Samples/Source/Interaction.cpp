// The Puzzle and Collection scenes: switches, pickups and goals (rotators and doors have their own files). The camera
// reaching an open goal completes the attempt; Space pauses the puzzle in free flight.

#include "SampleSystems.hpp"

#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Platform/Input.hpp"

#include <cmath>
#include <format>

namespace Samples
{
	namespace
	{
		using namespace Raven;

		// Collects picked pickups and reports whether every scene pickup is collected.
		bool UpdatePickups(const SceneAccess& scene, std::span<const PickHit> picks)
		{
			bool changed = false;
			for (const auto& pick : picks)
			{
				// A left press collects; releases and the right button do nothing here.
				if (pick.Button != MouseButton::Left || pick.Released)
					continue;
				auto* pickup = scene.TryGet<PickupComponent>(pick.Entity);
				if (!pickup || pickup->Collected)
					continue;
				pickup->Collected = true;
				if (auto* mesh = scene.TryGet<ECS::StaticMeshComponent>(pick.Entity))
					mesh->Tint = { .25f, .32f, .36f, 1 };
				changed = true;
			}
			std::size_t total = 0;
			std::size_t collected = 0;
			scene.View<const PickupComponent>().Each([&](ECS::Entity, const PickupComponent& pickup)
			{
				++total;
				collected += pickup.Collected ? 1 : 0;
			});
			if (changed)
			{
				Log(LogLevel::Info, std::format("Collected {}/{}", collected, total));
				if (collected == total)
					Log(LogLevel::Info, "All pickups collected. Fly to the cyan exit.");
			}
			return collected == total;
		}
	}

	// The puzzle's switches, pickups and goal; InteractionSystem runs it in free flight only.
	void UpdateInteraction(SystemContext& context, ECS::Entity camera)
	{
		const auto& scene = context.World;
		auto* const attemptState = scene.Single<AttemptComponent>();
		if (!attemptState)
			return;
		auto& attempt = *attemptState;
		const bool hasPickups = scene.Single<const PickupComponent>() != nullptr;
		if (!attempt.Announced)
		{
			if (hasPickups)
				Log(LogLevel::Info, "Collection: left-click the gold pickups, then fly to the cyan exit. R restarts.");
			else if (scene.Single<const SwitchComponent>() != nullptr)
				Log(LogLevel::Info, "Puzzle: left-click both orange switches, wait for the gate to open, then fly to the cyan goal. R restarts.");
			attempt.Announced = true;
		}
		const bool readyToExit = attempt.Completed || !hasPickups || UpdatePickups(scene, context.Picks);
		if (context.Actions.WasPressed(Pause))
			attempt.Paused = !attempt.Paused;
		// Scene flow (GameServices): applied between frames, so this update still finishes.
		if (attempt.Completed && context.Actions.WasPressed(Continue))
			context.Services.RequestNextScene();
		if (!attempt.Completed)
			for (const auto& pick : context.Picks)
			{
				auto* state = scene.TryGet<SwitchComponent>(pick.Entity);
				if (!state || pick.Button != MouseButton::Left || pick.Released)
					continue;
				state->Active = !state->Active;
				++attempt.SwitchActivations;
				if (auto* mesh = scene.TryGet<ECS::StaticMeshComponent>(pick.Entity))
					mesh->Tint = state->Active ? Vec4{ .1f, 1, .15f, 1 } : Vec4{ 1, .4f, .1f, 1 };
				Log(LogLevel::Info, state->Active ? "Switch activated" : "Switch deactivated");
			}
		if (!attempt.Completed && readyToExit && scene.Owns(camera))
		{
			const auto eye = scene.GetWorldTransform(camera);
			scene.View<const GoalComponent, const ECS::TransformComponent>().Each(
				[&](ECS::Entity entity, const GoalComponent& goal, const ECS::TransformComponent&)
				{
					if (!goal.Door.IsNull())
					{
						const auto* door = scene.TryGet<const DoorComponent>(scene.Resolve(goal.Door));
						if (!door || door->Progress < 1)
							return true;
					}
					const auto world = scene.GetWorldTransform(entity);
					if (std::hypot(eye(0, 3) - world(0, 3), eye(1, 3) - world(1, 3), eye(2, 3) - world(2, 3)) > goal.Radius)
						return true;
					attempt.Completed = true;
					if (auto* mesh = scene.TryGet<ECS::StaticMeshComponent>(entity))
						mesh->Tint = { .12f, 1, .12f, 1 };
					return false;
				});
		}
		if (attempt.Completed && !attempt.CompletionNotified)
		{
			attempt.CompletionNotified = true;
			Log(LogLevel::Info, "Goal completed. Enter continues to the next scene; R restarts.");
			scene.View<const DemoComponent>().Each([&](ECS::Entity, const DemoComponent& demo)
			{
				if (demo.WinSound.IsValid())
					context.Services.PlaySound(demo.WinSound);
				return false;
			});
		}
	}

	void InteractionSystem(SystemContext& context)
	{
		if (!FreeFlight(context))
			return;
		// R restarts any scene, also one without a puzzle (the orbit demo resets its camera instead).
		if (context.Actions.WasPressed(Restart))
			context.Services.RequestRestart();
		UpdateInteraction(context, ActiveCamera(context.World));
	}

	// Benchmarks read the first rotor's phase from the frame trace (scripts/Benchmark3D.py).
	void TraceSystem(SystemContext& context)
	{
		if (const auto* rotor = context.World.TryGet<const ECS::TransformComponent>(context.World.Find("benchmark-rotor-0")))
			context.Services.SetTracePhase(rotor->Rotation.Y);
	}
}
