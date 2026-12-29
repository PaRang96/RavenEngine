#pragma once

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Core/Parallel.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace Raven
{
	class Scene;

	// A world transform between two others: positions and scales in a straight line, rotations the short way round
	// (docs/CrowdsDesign.md, section 18). Place.comp.hlsl draws objects with the same blend.
	RAVEN_API Mat4 BlendPlaces(const Mat4& from, const Mat4& to, float alpha) noexcept;

	// Render interpolation between fixed ticks (docs/GameServicesDesign.md, FD-34). For entities
	// tagged InterpolateComponent, and for dynamic and kinematic physics bodies, it keeps the local
	// transform at the start of the latest fixed step and after it. The render world draws each between the two
	// on the GPU (docs/CrowdsDesign.md, section 18), so game code, saves, the steps and the world transforms only ever
	// see a step's value.
	class TransformInterpolator final
	{
	public:
		struct Entry
		{
			ECS::Entity Target;
			ECS::TransformComponent Previous;
			ECS::TransformComponent Current;
			bool HasPrevious = false;
			bool HasCurrent = false;
			// Reached by this frame's BeforeStep or AfterSteps; others are dropped.
			bool Seen = false;
		};

		// Before each fixed step: the transforms that step starts from. Both walk every moving entity, on the workers
		// when given.
		RAVEN_API void BeforeStep(Scene& scene, JobSystem* workers = nullptr);
		// After the frame's steps: the latest tick.
		RAVEN_API void AfterSteps(Scene& scene, JobSystem* workers = nullptr);
		// Draws every entity at its latest tick until the next step: after a pause or a reset.
		RAVEN_API void Snap() noexcept;
		// A new scene: forget everything.
		void Clear() noexcept;
		std::size_t GetCount() const noexcept { return m_Entries.size(); }
		// The entities and their two ticks. An entry without HasCurrent has not finished a step yet.
		std::span<const Entry> GetEntries() const noexcept { return m_Entries; }
		// Changes whenever an entry's ticks may have.
		std::uint64_t GetRevision() const noexcept { return m_Revision; }
		// Changes whenever entries come, go, move to another position or finish their first step.
		std::uint64_t GetMembersRevision() const noexcept { return m_Members; }

	private:
		// Entities tagged InterpolateComponent, and dynamic and kinematic bodies and movers: function(entry, transform),
		// on several threads at once for entities that have an entry, then one by one for those given one.
		template<typename Function>
		void ForEachMoving(Scene& scene, const ParallelWork& parallel, Function&& function);

		Entry& Find(ECS::Entity entity);
		// The entity's entry, or null; changes nothing.
		Entry* FindExisting(ECS::Entity entity) noexcept;

		// Dense, because armies move every step: thousands of entries are walked several times a frame.
		std::vector<Entry> m_Entries;
		// The entry of an entity's registry index; an index used again finds another Target there.
		std::vector<std::uint32_t> m_SlotOfIndex;
		std::uint64_t m_Revision = 0;
		std::uint64_t m_Members = 0;
		// Per parallel run, the moving entities met without an entry; kept for their memory.
		std::vector<std::vector<std::pair<ECS::Entity, ECS::TransformComponent>>> m_Added;
	};
}
