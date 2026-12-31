#pragma once

#include "Raven/Physics/PhysicsQueries.hpp"

#include <algorithm>
#include <vector>

namespace Raven
{
	// Physics queries where there is no physics world, in tools and smoke tests: every one misses.
	class NoPhysics final : public PhysicsQueries
	{
	public:
		std::optional<PhysicsHit> CastRay(Vec3, Vec3, float, std::uint32_t) const override { return std::nullopt; }
		std::optional<PhysicsHit> CastShape(const PhysicsShape&, Vec3, float, std::uint32_t) const override { return std::nullopt; }
		std::span<const ECS::Entity> Overlap(const PhysicsShape&, std::uint32_t, QuerySensors) const override { return {}; }
		std::span<const ECS::Entity> Overlap(ECS::Entity, std::uint32_t, QuerySensors) const override { return {}; }
		std::span<const ContactEvent> GetContacts() const noexcept override { return {}; }
		// One miss for each search, as callers count on. Empty ones, so sharing the lists between calls shows nothing.
		std::span<const UnitHit> FindNearestUnits(std::span<const UnitSearch> searches) const override
		{
			m_Misses.resize(std::max(m_Misses.size(), searches.size()));
			return std::span(m_Misses).first(searches.size());
		}
		UnitsInRange FindUnitsInRange(std::span<const UnitSearch> searches) const override
		{
			m_Starts.resize(std::max(m_Starts.size(), searches.size() + 1));
			return { {}, std::span(m_Starts).first(searches.size() + 1) };
		}
		std::optional<float> GetGroundHeight(float, float) const override { return std::nullopt; }
		std::optional<std::uint32_t> GetGroundRegion(float, float) const override { return std::nullopt; }

	private:
		mutable std::vector<UnitHit> m_Misses;
		mutable std::vector<std::uint32_t> m_Starts;
	};
}
