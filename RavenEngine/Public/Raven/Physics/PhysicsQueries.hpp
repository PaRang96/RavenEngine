#pragma once

#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>
#include <optional>
#include <span>

namespace Raven
{
	enum class ContactEventKind : std::uint8_t
	{
		Begin,
		End,
	};

	// Two colliders started or stopped touching (docs/GameServicesDesign.md, FD-32). A is the
	// entity with the smaller persistent ID. Sensor, Point and Normal (from A toward B) are set on
	// Begin. Bodies falling asleep stay touching; a removed entity's contacts end at the next step.
	struct ContactEvent
	{
		ContactEventKind Kind = ContactEventKind::Begin;
		ECS::EntityRef A;
		ECS::EntityRef B;
		// True when either collider is a sensor.
		bool Sensor = false;
		Vec3 Point{};
		Vec3 Normal{};
	};

	struct PhysicsHit
	{
		ECS::Entity Entity;
		Vec3 Point{};
		// The surface normal at Point, facing the query.
		Vec3 Normal{};
		// Along the ray or sweep, in meters.
		float Distance = 0.0f;
	};

	// A query volume in world space; Size follows ColliderComponent.
	struct PhysicsShape
	{
		ECS::ColliderShape Shape = ECS::ColliderShape::Sphere;
		Vec3 Size{ 0.5f, 0.5f, 0.5f };
		Vec3 Position{};
		// XYZ Euler radians, like TransformComponent.
		Vec3 Rotation{};
	};

	// The farthest a unit search looks, in metres.
	inline constexpr float MaxUnitSearchRange = 100.0f;

	// One question about the movers around a place (docs/CrowdsDesign.md, CR7).
	struct UnitSearch
	{
		// The height does not matter.
		Vec3 Position{};
		// Metres, up to MaxUnitSearchRange.
		float Range = 0.0f;
		// A bit for each MoverComponent::Layer that counts. With a layer for each army, an army finds its enemies.
		std::uint32_t Layers = ECS::AllPhysicsLayers;
		// Left out, usually the one that asks.
		ECS::Entity Ignore;
	};

	struct UnitHit
	{
		// Null when nothing was found.
		ECS::Entity Entity;
		// Metres along the ground plane.
		float Distance = 0.0f;
	};

	// The movers each of many searches found.
	struct UnitsInRange
	{
		std::span<const UnitHit> Hits;
		// Where each search's hits start, and the end of the last one's.
		std::span<const std::uint32_t> Starts;

		std::size_t GetCount() const noexcept { return Starts.empty() ? 0 : Starts.size() - 1; }
		// The hits of one search, ordered by persistent ID.
		std::span<const UnitHit> operator[](std::size_t search) const noexcept
		{
			return Hits.subspan(Starts[search], Starts[search + 1] - Starts[search]);
		}
	};

	// Whether an overlap also finds sensors.
	enum class QuerySensors : std::uint8_t
	{
		Skip,
		// The shapes a character can be hit on are sensors, so they push nobody (docs/Physics.md).
		Include,
	};

	// Collision queries and contact events of the scene's physics world, reached through
	// SystemContext::Physics. Queries see the world after the latest fixed step; changes game code
	// made since then reach it at the next step. Queries skip sensors, unless an overlap asks for
	// them. Results are borrowed for the current system call.
	class PhysicsQueries
	{
	public:
		// The closest hit along a ray. Direction need not be normalized.
		virtual std::optional<PhysicsHit> CastRay(Vec3 origin, Vec3 direction, float maxDistance,
			std::uint32_t layers = ECS::AllPhysicsLayers) const = 0;
		// The first hit of a shape moved along direction by up to maxDistance.
		virtual std::optional<PhysicsHit> CastShape(const PhysicsShape& shape, Vec3 direction, float maxDistance,
			std::uint32_t layers = ECS::AllPhysicsLayers) const = 0;
		// Entities whose colliders overlap the shape, ordered by persistent ID.
		virtual std::span<const ECS::Entity> Overlap(const PhysicsShape& shape,
			std::uint32_t layers = ECS::AllPhysicsLayers, QuerySensors sensors = QuerySensors::Skip) const = 0;
		// The same for the shape of an entity's own ColliderComponent, where the entity is now, without that entity: what a
		// sword touches at the moment of its blow. Make it a sensor, so it touches nothing in between.
		virtual std::span<const ECS::Entity> Overlap(ECS::Entity collider,
			std::uint32_t layers = ECS::AllPhysicsLayers, QuerySensors sensors = QuerySensors::Skip) const = 0;
		// During a fixed step: the contacts that began or ended in the previous physics step, ordered
		// by entity pair. Empty in the Control and Update phases.
		virtual std::span<const ContactEvent> GetContacts() const noexcept = 0;
		// The nearest mover for each search, crowd units and characters alike; of two equally near the one with the
		// smaller persistent ID. Ask for many units at once: the searches run on the engine's workers. Found while
		// the scene has a crowd unit; without one there is nothing to find.
		virtual std::span<const UnitHit> FindNearestUnits(std::span<const UnitSearch> searches) const = 0;
		// Every mover in range of each search.
		virtual UnitsInRange FindUnitsInRange(std::span<const UnitSearch> searches) const = 0;
		// The height of the ground a crowd unit would stand on; empty where none can, and in a scene without a crowd
		// unit. Far cheaper than a ray.
		virtual std::optional<float> GetGroundHeight(float x, float y) const = 0;
		// Which patch of that ground a place is on: crowd units walk between places of one patch, never to another, such
		// as the top of a rock or of a wall. Places on one patch give one number. Empty where GetGroundHeight is.
		virtual std::optional<std::uint32_t> GetGroundRegion(float x, float y) const = 0;

	protected:
		~PhysicsQueries() = default;
	};
}
