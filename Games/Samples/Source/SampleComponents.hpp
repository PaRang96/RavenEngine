#pragma once

// Components of the 3D sample game. The host never compiles them: the module declares them
// (RavenRegisterSystems), and scene files store them by name (docs/DataModelDesign.md, FD-17).

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"

#include <array>
#include <cstdint>

namespace Samples
{
	using Raven::Vec3;
	using Raven::ECS::EntityRef;

	struct SwitchComponent : Raven::ECS::Component
	{
		bool Active = false;
		RAVEN_COMPONENT(Samples::SwitchComponent, Active);
	};

	struct RotatorComponent : Raven::ECS::Component
	{
		// Null means continuous rotation at Rotation radians per second.
		EntityRef Switch;
		Vec3 BaseRotation{};
		// With a switch, the full offset reached when the switch is active.
		Vec3 Rotation{};
		float Duration = 1.0f;
		float Progress = 0.0f;
		Vec3 OffsetRotation{};
		RAVEN_COMPONENT(Samples::RotatorComponent, Switch, BaseRotation, Rotation, Duration, Progress, OffsetRotation);
	};

	struct DoorComponent : Raven::ECS::Component
	{
		std::array<EntityRef, 4> RequiredRotators{};
		std::uint32_t RequiredCount = 0;
		Vec3 ClosedPosition{};
		Vec3 OpenOffset{};
		float Duration = 1.0f;
		float Progress = 0.0f;
		RAVEN_COMPONENT(Samples::DoorComponent, RequiredRotators, RequiredCount, ClosedPosition, OpenOffset,
			Duration, Progress);
	};

	struct GoalComponent : Raven::ECS::Component
	{
		// Null means the goal is always open.
		EntityRef Door;
		float Radius = 1.0f;
		RAVEN_COMPONENT(Samples::GoalComponent, Door, Radius);
	};

	struct PickupComponent : Raven::ECS::Component
	{
		bool Collected = false;
		RAVEN_COMPONENT(Samples::PickupComponent, Collected);
	};

	// One per scene: the state of the current attempt.
	struct AttemptComponent : Raven::ECS::Component
	{
		bool Completed = false;
		bool Paused = false;
		bool Announced = false;
		bool CompletionNotified = false;
		std::uint32_t SwitchActivations = 0;
		RAVEN_COMPONENT(Samples::AttemptComponent, Completed, Paused, Announced, CompletionNotified, SwitchActivations);
	};

	// The orbit demo camera (`--orbit`): arrows orbit Target, the wheel zooms, Home or R returns
	// to the authored pose.
	struct OrbitCameraComponent : Raven::ECS::Component
	{
		Vec3 Target{};
		Vec3 HomePosition{};
		Vec3 HomeRotation{};
		RAVEN_COMPONENT(Samples::OrbitCameraComponent, Target, HomePosition, HomeRotation);
	};

	// The mesh T rotates in free flight, and the orbit demo animates.
	struct ControlledMeshComponent : Raven::ECS::Component
	{
		Vec3 InitialRotation{};
		RAVEN_COMPONENT(Samples::ControlledMeshComponent, InitialRotation);
	};

	// The goal marker; F6 swaps its mesh with the controlled mesh.
	struct BeaconComponent : Raven::ECS::Component
	{
		Vec3 InitialRotation{};
		RAVEN_COMPONENT(Samples::BeaconComponent, InitialRotation);
	};

	// One per scene: orbit-demo state and the sounds of the scene.
	struct DemoComponent : Raven::ECS::Component
	{
		Raven::AssetRef<Raven::AudioAsset> WinSound;
		// The orbit demo animates the controlled mesh and the beacon (scenes without authored motion).
		bool OrbitAnimation = false;
		bool Animate = true;
		float Angle = 0.0f;
		RAVEN_COMPONENT(Samples::DemoComponent, WinSound, OrbitAnimation, Animate, Angle);
	};

	// A mover that walks around a circle in the Physics scene (docs/GameServicesDesign.md, FD-47).
	struct PatrolComponent : Raven::ECS::Component
	{
		Raven::Vec3 Center{};
		float Radius = 3.0f;
		// Meters per second along the circle; negative walks the other way.
		float Speed = 3.0f;
		float Angle = 0.0f;
		RAVEN_COMPONENT(Samples::PatrolComponent, Center, Radius, Speed, Angle);
	};

	// The physics layer of what a sword can hit of a Knight: the capsule it walks with.
	inline constexpr std::uint8_t HitLayer = 2;

	// A Knight of the Characters scene (docs/CharactersDesign.md): it plays an animation graph.
	struct CharacterComponent : Raven::ECS::Component
	{
		// Walked by the player; the others go around Center at Radius, or stand with Radius 0.
		bool Steered = false;
		Raven::Vec3 Center{};
		float Radius = 0.0f;
		// Stands at Center and steps this far in for each of its swings, then back; none for the others.
		Raven::Vec3 StepIn{};
		// Seconds into its round of standing, walking and running.
		float Clock = 0.0f;
		Raven::AssetRef<Raven::SoundAsset> StepSound;
		Raven::AssetRef<Raven::SoundAsset> SwingSound;
		Raven::AssetRef<Raven::SoundAsset> HitSound;
		// The entity with the sword's collider, on a joint of the hand.
		Raven::ECS::EntityRef Sword;
		RAVEN_COMPONENT(Samples::CharacterComponent, Steered, Center, Radius, StepIn, Clock, StepSound, SwingSound, HitSound, Sword);
	};

	// The Battle scene's rules and its clips, one per scene (docs/CrowdsDesign.md, CR7 and CR8).
	struct BattleComponent : Raven::ECS::Component
	{
		std::array<Raven::AssetRef<Raven::AnimationAsset>, 2> Walks{};
		std::array<Raven::AssetRef<Raven::AnimationAsset>, 2> Runs{};
		std::array<Raven::AssetRef<Raven::AnimationAsset>, 2> Idles{};
		std::array<Raven::AssetRef<Raven::AnimationAsset>, 2> Hits{};
		std::array<Raven::AssetRef<Raven::AnimationAsset>, 2> Deaths{};
		Raven::AssetRef<Raven::AnimationAsset> Attack;
		// Seconds into Attack at which the blow lands.
		float BlowAt = 0.5f;
		// How far a unit sees an enemy, and between their middles how near it must be to strike, in metres.
		float Sight = 12.0f;
		float Reach = 1.7f;
		// Between two neighbours of a company in formation, middle to middle, in metres.
		float Spacing = 1.5f;
		// On the way to its goal and toward an enemy, in metres a second.
		float WalkSpeed = 1.8f;
		float RunSpeed = 3.6f;
		float Health = 100.0f;
		// A blow takes between these.
		float LeastDamage = 15.0f;
		float MostDamage = 35.0f;
		// Seconds a fallen unit lies there. Another sets out from behind its army at once.
		float FallenSeconds = 4.0f;
		// How far from the middle reinforcements arrive, in metres.
		float RearDistance = 104.0f;
		// And over what width, in metres: the army's.
		float RearWidth = 75.0f;
		RAVEN_COMPONENT(Samples::BattleComponent, Walks, Runs, Idles, Hits, Deaths, Attack, BlowAt, Sight, Reach, Spacing, WalkSpeed,
			RunSpeed, Health, LeastDamage, MostDamage, FallenSeconds, RearDistance, RearWidth);
	};

	enum class BattleState : std::uint8_t
	{
		// Walks to its goal or an enemy, or waits its turn.
		Ready = 0,
		Strikes = 1,
		Flinches = 2,
		Fallen = 3,
	};

	// What a company does once at its place (docs/CrowdsDesign.md, section 19).
	enum class BattleStance : std::uint8_t
	{
		// Holds its ground: each unit fights the enemies near its own place and goes back to it.
		Guard = 0,
		// Goes after the enemy wherever it is, as ordered onto an enemy.
		Chase = 1,
	};

	// A unit of the Battle scene.
	struct BattleUnitComponent : Raven::ECS::Component
	{
		static constexpr std::uint16_t NoPlace = 0xffff;

		// 0 west, 1 east; units of an army are on the physics layer army + 1.
		std::uint8_t Army = 0;
		BattleState State = BattleState::Ready;
		// A block of units that is selected and sent together, and the unit's place in it: rank by rank, the front rank
		// first, each from its left file. NoPlace until the company gives it one (a reinforcement).
		std::uint16_t Company = 0;
		std::uint16_t Place = 0;
		// The company's shape and where it faces, the same for all its units (docs/CrowdsDesign.md, section 19): files
		// across, and the direction of its front.
		std::uint16_t Wide = 10;
		float FacingX = 1.0f;
		float FacingY = 0.0f;
		BattleStance Stance = BattleStance::Guard;
		// On its way to its place since the last order: it fights what it meets. Once there it holds it.
		bool Marching = true;
		// Its own random numbers, which also spread the units' searches over the steps.
		std::uint32_t Random = 1;
		float Health = 100.0f;
		// Seconds until it may strike again or change its clip, or since it fell.
		float Timer = 0.0f;
		// The enemy it fights. Not stored in files: a loaded unit looks for one again.
		Raven::ECS::Entity Target;
		RAVEN_COMPONENT(Samples::BattleUnitComponent, Army, State, Company, Place, Wide, FacingX, FacingY, Stance, Marching, Random,
			Health, Timer, Target);
	};

	// How a unit moves, for the scene's generator and for reinforcements alike: as wide as a Knight, whose helmet is
	// its widest part (1.22 m, and 0.77 m forward).
	inline Raven::ECS::MoverComponent BattleMover(const BattleComponent& battle, std::uint8_t army)
	{
		Raven::ECS::MoverComponent mover;
		mover.Backend = Raven::ECS::MoverBackend::Crowd;
		mover.Origin = Raven::ECS::MoverOrigin::Feet;
		mover.Layer = static_cast<std::uint8_t>(army + 1);
		mover.MaxSpeed = battle.WalkSpeed;
		mover.Radius = 0.65f;
		return mover;
	}

	// Where a unit stands in its company, from the middle of the company's front rank: back by rank, across by file, the
	// first file on the left (docs/CrowdsDesign.md, section 19).
	inline Raven::Vec3 PlaceInCompany(const BattleComponent& battle, const BattleUnitComponent& unit)
	{
		const std::uint16_t wide = unit.Wide > 0 ? unit.Wide : std::uint16_t{ 1 };
		const float rank = static_cast<float>(unit.Place / wide);
		const float file = static_cast<float>(unit.Place % wide) - 0.5f * static_cast<float>(wide - 1);
		const Raven::Vec3 forward{ unit.FacingX, unit.FacingY, 0.0f }, left{ -unit.FacingY, unit.FacingX, 0.0f };
		return forward * (-rank * battle.Spacing) + left * (-file * battle.Spacing);
	}

	// The player sends a company somewhere: a record of the input stream (FD-47). One for each company of an order.
	struct BattleOrderComponent : Raven::ECS::Component
	{
		std::uint8_t Army = 0;
		std::uint16_t Company = 0;
		// The middle of its front rank, the files across, and where it faces.
		Raven::Vec3 Goal{};
		std::uint16_t Wide = 10;
		float FacingX = 1.0f;
		float FacingY = 0.0f;
		BattleStance Stance = BattleStance::Guard;
		RAVEN_COMPONENT(Samples::BattleOrderComponent, Army, Company, Goal, Wide, FacingX, FacingY, Stance);
	};

	// The companies the player has selected, one per scene, all of one army. View state, never read by the fight.
	struct BattleSelectionComponent : Raven::ECS::Component
	{
		bool Any = false;
		std::uint8_t Army = 0;
		// A bit for each company.
		std::uint64_t Companies = 0;
		RAVEN_COMPONENT(Samples::BattleSelectionComponent, Any, Army, Companies);
	};

	// One per scene: Overlook's fog of war (docs/VisualQualityDesign.md, V8, the screen mask). A square of ground, cut
	// into cells, that the units with a VisionComponent see; the rest is explored ground, dimmed and grayed.
	struct FogOfWarComponent : Raven::ECS::Component
	{
		// The square's lowest corner and side, in metres, and the cells along a side.
		float MinX = -120.0f;
		float MinY = -120.0f;
		float Size = 240.0f;
		std::int32_t Cells = 240;
		// How visible explored ground no unit sees is, 0 to 1, and how a fully hidden place looks.
		float Explored = 0.4f;
		float HiddenBrightness = 0.25f;
		float HiddenSaturation = 0.3f;
		// Set once the mask is drawn; the units stand still, so it is drawn once per scene start.
		bool Applied = false;
		RAVEN_COMPONENT(Samples::FogOfWarComponent, MinX, MinY, Size, Cells, Explored, HiddenBrightness, HiddenSaturation,
			Applied);
	};

	// What a unit sees for the fog of war: the ground within Radius metres.
	struct VisionComponent : Raven::ECS::Component
	{
		float Radius = 10.0f;
		RAVEN_COMPONENT(Samples::VisionComponent, Radius);
	};

	// The transparent sprite whose draw order O or F1 toggles.
	struct OrderToggleComponent : Raven::ECS::Component
	{
		RAVEN_COMPONENT(Samples::OrderToggleComponent);
	};
}
