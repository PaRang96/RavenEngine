#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>

namespace Raven::ECS
{
	// Collision layers (docs/GameServicesDesign.md, FD-32). Every layer collides with every other
	// layer; queries choose layers with a mask.
	inline constexpr std::uint8_t PhysicsLayerCount = 16;
	inline constexpr std::uint32_t AllPhysicsLayers = (1u << PhysicsLayerCount) - 1;

	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class ColliderShape : std::uint8_t
	{
		// Size is the half extent on each local axis.
		Box = 0,
		// Size.X is the radius.
		Sphere = 1,
		// Along local Z: Size.X is the radius, Size.Z half the length of the straight part.
		Capsule = 2,
	};

	// A collision shape on the entity (FD-32). Without a RigidBodyComponent it is static. Sizes are
	// multiplied by the entity's world scale; spheres need a uniform scale and capsules an equal X
	// and Y scale. An invalid collider is logged once and the entity is left out of the world.
	struct ColliderComponent : Component
	{
		ColliderShape Shape = ColliderShape::Box;
		Vec3 Size{ 0.5f, 0.5f, 0.5f };
		// The shape's center in the entity's local space, before scale.
		Vec3 Offset{};
		// Reports contacts but does not push anything.
		bool Sensor = false;
		// Below PhysicsLayerCount.
		std::uint8_t Layer = 0;

		RAVEN_COMPONENT(Raven::ECS::ColliderComponent, Shape, Size, Offset, Sensor, Layer);
		RAVEN_COMPONENT_DISPLAY(
			Field("Shape").Choices("Box, Sphere, Capsule"),
			Field("Size").Label("Half size").Unit("m"),
			Field("Offset").Unit("m"),
			Field("Layer").Range(0.0, 15.0).Step(1.0));
	};

	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class MotionType : std::uint8_t
	{
		// Never moves by simulation; may follow its transform.
		Static = 0,
		// Moved by game code through its transform; pushes dynamic bodies but nothing pushes it.
		Kinematic = 1,
		// Moved by the simulation. Must be a scene root.
		Dynamic = 2,
	};

	// Simulation values for an entity with a ColliderComponent (FD-32). The engine writes the
	// transform and both velocities of dynamic bodies after every fixed step; game code may write
	// them too, which teleports the body or changes its velocity. Velocities are component values,
	// so scene files, saves and field migration carry them.
	struct RigidBodyComponent : Component
	{
		MotionType Motion = MotionType::Dynamic;
		// Kilograms; dynamic bodies only.
		float Mass = 1.0f;
		float Friction = 0.5f;
		// 0 (no bounce) to 1.
		float Restitution = 0.0f;
		// World space, meters per second.
		Vec3 LinearVelocity{};
		// World space, radians per second.
		Vec3 AngularVelocity{};
		// Continuous collision for fast bodies such as projectiles, which could pass through thin walls.
		bool Continuous = false;

		RAVEN_COMPONENT(Raven::ECS::RigidBodyComponent, Motion, Mass, Friction, Restitution, LinearVelocity,
			AngularVelocity, Continuous);
		RAVEN_COMPONENT_DISPLAY(
			Field("Motion").Choices("Static, Kinematic, Dynamic"),
			Field("Mass").Unit("kg").Range(0.001, 1'000'000.0),
			Field("Friction").Range(0.0, 2.0).Slider(),
			Field("Restitution").Label("Bounciness").Range(0.0, 1.0).Slider(),
			Field("LinearVelocity").Label("Velocity").Unit("m/s"),
			Field("AngularVelocity").Label("Angular velocity").Unit("rad/s"),
			Field("Continuous").Label("Continuous collision"));
	};

	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class MoverBackend : std::uint8_t
	{
		// Precise, collision-correct movement for tens of characters (Jolt's virtual character).
		Character = 0,
		// Thousands of units (docs/CrowdsDesign.md, CR5): they walk on static colliders, around obstacles and each other,
		// and make way for characters. No Jolt body, so rays, sensors and contacts do not find them
		// (PhysicsQueries::FindNearestUnits does); they do not jump, push bodies or ride moving ground, every unit
		// climbs the slopes MaxSlope allows by default, and none walks below a roof or a bridge.
		Crowd = 1,
	};

	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class MoverOrigin : std::uint8_t
	{
		// The entity's position is the middle of the capsule.
		Center = 0,
		// It is the capsule's lowest point, as the models of characters have theirs.
		Feet = 1,
	};

	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class MoverGround : std::uint8_t
	{
		// Standing on walkable ground.
		OnGround = 0,
		// Touching ground too steep to stand on; it slides.
		OnSteepGround = 1,
		// Touching something that does not hold it up.
		NotSupported = 2,
		InAir = 3,
	};

	// Moves an entity as a capsule that slides along walls, walks up slopes and steps, rides moving
	// ground and pushes dynamic bodies (docs/GameServicesDesign.md, FD-47). Game code writes the first
	// block in fixed steps; the engine writes the second after each step, together with the entity's
	// position. The entity must be a scene root without a ColliderComponent or RigidBodyComponent.
	// Writing its transform teleports it; writing Velocity changes its momentum.
	struct MoverComponent : Component
	{
		// World space, meters per second. With gravity, X and Y steer and a positive Z jumps when the
		// mover stands on walkable ground. Without gravity (GravityScale 0) all three steer.
		Vec3 DesiredVelocity{};
		// Limits the steering part of DesiredVelocity.
		float MaxSpeed = 6.0f;
		float GravityScale = 1.0f;
		// The capsule: radius, and half the length of the straight part along Z. Origin says where on it the entity is.
		float Radius = 0.4f;
		float HalfHeight = 0.5f;
		// The steepest walkable slope, in radians.
		float MaxSlope = 0.87f;
		// Below PhysicsLayerCount; queries and sensors see the mover on this layer.
		std::uint8_t Layer = 0;
		MoverBackend Backend = MoverBackend::Character;
		MoverOrigin Origin = MoverOrigin::Center;

		Vec3 Velocity{};
		MoverGround Ground = MoverGround::InAir;
		Vec3 GroundNormal{};
		// For the next step only: how fast the entity's animation graph moves it over the ground (`movement` in the graph's
		// file), and how much of the steering that takes the place of, 0 to 1. MaxSpeed does not limit it.
		Vec3 ClipVelocity{};
		float ClipShare = 0.0f;

		RAVEN_COMPONENT(Raven::ECS::MoverComponent, DesiredVelocity, MaxSpeed, GravityScale, Radius, HalfHeight,
			MaxSlope, Layer, Backend, Origin, Velocity, Ground, GroundNormal, ClipVelocity, ClipShare);
		RAVEN_COMPONENT_DISPLAY(
			Field("DesiredVelocity").Label("Desired velocity").Unit("m/s"),
			Field("MaxSpeed").Label("Maximum speed").Unit("m/s").Range(0.0, 1'000.0),
			Field("GravityScale").Label("Gravity scale").Range(-10.0, 10.0).Step(0.1),
			Field("Radius").Unit("m").Range(0.01, 100.0),
			Field("HalfHeight").Label("Half height").Unit("m").Range(0.0, 100.0),
			Field("MaxSlope").Label("Steepest slope").Angle().Range(0.0, 90.0).Step(1.0),
			Field("Layer").Range(0.0, 15.0).Step(1.0),
			Field("Backend").Choices("Character, Crowd"),
			Field("Origin").Choices("Center, Feet"),
			Field("Velocity").Unit("m/s").ReadOnly(),
			Field("Ground").Choices("On ground, On steep ground, Not supported, In air").ReadOnly(),
			Field("GroundNormal").Label("Ground normal").Direction().ReadOnly(),
			Field("ClipVelocity").Label("Clip velocity").Unit("m/s").ReadOnly(),
			Field("ClipShare").Label("Clip share").ReadOnly());
	};

	// Sends a mover of the crowd backend somewhere, around obstacles, at its MaxSpeed (docs/CrowdsDesign.md, CR6). While
	// Active it takes the place of DesiredVelocity. Give the units of one group the same Goal and an Offset each: they
	// share one path search, keep their formation where the way is open, and end side by side. The character backend
	// does not use it.
	struct MoverGoalComponent : Component
	{
		static constexpr float NoWay = -1.0f;

		// World space; the height does not matter.
		Vec3 Goal{};
		// This unit's own place, from Goal.
		Vec3 Offset{};
		bool Active = true;
		// It waits behind its own side (MoverComponent::Layer) rather than squeeze through, as ranks do. Not for groups
		// that must pass through each other or a narrow gap: they jam.
		bool KeepsApart = false;

		// Written by the engine. The way straight to its place is open, looked at every few steps.
		bool Direct = false;
		// At its place. Pushed away, it walks back.
		bool Arrived = false;
		// Metres still to walk, about; NoWay when no way leads there.
		float Remaining = 0.0f;

		RAVEN_COMPONENT(Raven::ECS::MoverGoalComponent, Goal, Offset, Active, KeepsApart, Direct, Arrived, Remaining);
		RAVEN_COMPONENT_DISPLAY(
			Field("Goal").Unit("m"),
			Field("Offset").Unit("m"),
			Field("KeepsApart").Label("Keeps apart"),
			Field("Direct").ReadOnly(),
			Field("Arrived").ReadOnly(),
			Field("Remaining").Unit("m").ReadOnly());
	};
}
