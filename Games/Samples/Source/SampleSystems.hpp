#pragma once

// The sample game's systems, one file per object (FreeFly, OrbitCamera, Demo, Patrol, Characters, BattleUnits, BattleArmies,
// BattleFormation, BattleCommand, Interaction, Rotators, Doors, FogOfWar),
// and the helpers they share. SamplesGame.cpp only registers.

#include "SampleComponents.hpp"

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Core/FrameTime.hpp"
#include "Raven/Core/GameSystems.hpp"
#include "Raven/Platform/Input.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace Samples
{
	using namespace Raven;

	// Mapped actions (FD-29), so a developer key never takes them silently. Space pauses the orbit
	// animation or, in free flight, the puzzle; O or F1 toggles the transparent order; G swaps the
	// mesh sources of the controlled mesh and the beacon (F6 is the developer's preview key). R
	// restarts the scene (in the orbit demo: resets the camera), and Enter continues to the next
	// scene once a goal is completed, also in a packaged player.
	inline constexpr std::string_view PlayContext = "Samples.Play";
	inline constexpr std::string_view PauseAction = "Pause";
	inline constexpr std::string_view OrderAction = "ToggleOrder";
	inline constexpr std::string_view SwapAction = "SwapMeshes";
	inline constexpr std::string_view RestartAction = "Restart";
	inline constexpr std::string_view ContinueAction = "Continue";
	inline constexpr ActionId Pause{ PauseAction };
	inline constexpr ActionId ToggleOrder{ OrderAction };
	inline constexpr ActionId SwapMeshes{ SwapAction };
	inline constexpr ActionId Restart{ RestartAction };
	inline constexpr ActionId Continue{ ContinueAction };

	// The Characters scene's Knight: active only while a scene has one (Characters.cpp).
	inline constexpr std::string_view CharacterContext = "Samples.Character";
	inline constexpr std::string_view CharacterXAction = "WalkX";
	inline constexpr std::string_view CharacterYAction = "WalkY";
	inline constexpr std::string_view CharacterRunAction = "Run";
	inline constexpr std::string_view CharacterSwingAction = "Swing";
	inline constexpr std::string_view CharacterDodgeAction = "Dodge";
	inline constexpr std::string_view CharacterHitAction = "Hit";
	inline constexpr ActionId CharacterX{ CharacterXAction };
	inline constexpr ActionId CharacterY{ CharacterYAction };
	inline constexpr ActionId CharacterRun{ CharacterRunAction };
	inline constexpr ActionId CharacterSwing{ CharacterSwingAction };
	inline constexpr ActionId CharacterDodge{ CharacterDodgeAction };
	inline constexpr ActionId CharacterHit{ CharacterHitAction };

	// The first drawable frame after a pause carries a zero delta; long stalls are capped.
	inline float Delta(const SystemContext& context)
	{
		return static_cast<float>(std::clamp(context.Time.DeltaSeconds, 0.0, 0.1));
	}

	inline bool FreeFlight(const SystemContext& context)
	{
		return !context.Services.HasOption("orbit");
	}
	// Whether the puzzle mechanisms move this frame: free flight, a scene with an attempt, not paused (Rotators.cpp).
	bool PuzzleRunning(const SystemContext& context);
	// A switch-driven rotor's or a door's progress, moved toward 1 while active and toward 0 otherwise.
	inline float Approach(float progress, bool active, float delta, float duration)
	{
		constexpr float InteractionSpeed = 1.0f;
		return std::clamp(progress + (active ? 1.0f : -1.0f) * delta * InteractionSpeed / duration, 0.0f, 1.0f);
	}

	inline ECS::Entity ActiveCamera(const SceneAccess& scene)
	{
		ECS::Entity camera;
		scene.View<const ECS::ActiveCameraComponent, const ECS::CameraComponent>().Each(
			[&camera](ECS::Entity entity, const ECS::ActiveCameraComponent&, const ECS::CameraComponent&)
			{
				camera = entity;
				return false;
			});
		return camera;
	}

	template<typename Tag>
	ECS::Entity First(const SceneAccess& scene)
	{
		ECS::Entity found;
		scene.View<const Tag>().Each([&found](ECS::Entity entity, const Tag&)
		{
			found = entity;
			return false;
		});
		return found;
	}

	inline float MovementAxis(const InputState& input, Key positive, Key negative)
	{
		return static_cast<float>(static_cast<int>(input.IsKeyDown(positive)) - static_cast<int>(input.IsKeyDown(negative)));
	}

	inline float KeyStep(const InputState& input, Key key, float tapStep, float heldStep)
	{
		return (input.WasKeyPressed(key) ? tapStep : 0.0f) + (input.IsKeyDown(key) ? heldStep : 0.0f);
	}

	// The Battle scene's random numbers: xorshift, 0 to 1.
	inline float NextRandom(std::uint32_t& state)
	{
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return static_cast<float>(state >> 8) / 16777216.0f;
	}

	// The places a company can stand in (BattleFormation.cpp; docs/CrowdsDesign.md, section 22): those whose ground, and
	// the ground a unit's radius round them, is the patch most of its front ranks lie on (PhysicsQueries::GetGroundRegion), so a rock or
	// a wall in its ranks leaves a hole and not a crowd round it. Shape gives the company's Wide and facing, Goal the
	// middle of its front rank. Off the crowd's ground every place is open.
	struct OpenGround
	{
		const PhysicsQueries* Physics = nullptr;
		const BattleComponent* Battle = nullptr;
		BattleUnitComponent Shape;
		Vec3 Goal{};
		std::optional<std::uint32_t> Region;
		Vec3 At(std::size_t place) const;
		bool IsOpen(std::size_t place) const;
	};
	// The ground of a company sent to `goal`.
	OpenGround FindOpenGround(const PhysicsQueries& physics, const BattleComponent& battle, const BattleUnitComponent& shape,
		Vec3 goal);
	// The first `count` open places of a file, front to back: how both an order and the formation's upkeep fill a
	// company. A file that has left the ground (many closed places in a row) fills on behind its last open place.
	// Returns the holes between its men.
	std::size_t FillFile(const OpenGround& ground, std::uint16_t wide, std::size_t file, std::size_t count,
		std::vector<std::uint16_t>& places);

	// Fixed step.
	void PatrolSystem(SystemContext& context);
	void CharacterSystem(SystemContext& context);
	void CharacterEventSystem(SystemContext& context);
	void BattleOrderSystem(SystemContext& context);
	void BattleUnitSystem(SystemContext& context);
	void BattleFormationSystem(SystemContext& context);
	void BattleReinforcementSystem(SystemContext& context);
	// Control.
	void CharacterControlSystem(SystemContext& context);
	void BattleCommandSystem(SystemContext& context);
	// Update.
	void FreeFlySystem(SystemContext& context);
	void OrbitCameraSystem(SystemContext& context);
	void MeshRotationSystem(SystemContext& context);
	void InteractionSystem(SystemContext& context);
	void RotatorSystem(SystemContext& context);
	void DoorSystem(SystemContext& context);
	void DemoSystem(SystemContext& context);
	void TraceSystem(SystemContext& context);
	void FogOfWarSystem(SystemContext& context);
	void BattleSelectionSystem(SystemContext& context);
	void LightEditSystem(SystemContext& context);
}
