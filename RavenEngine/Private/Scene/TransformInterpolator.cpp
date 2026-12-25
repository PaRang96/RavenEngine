#include "Scene/TransformInterpolator.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>

namespace Raven
{
	namespace
	{
		constexpr std::uint32_t NoSlot = 0xffffffffu;
		// Entries one worker takes at a time.
		constexpr std::uint32_t Chunk = 512;

		bool Same(const ECS::TransformComponent& left, const ECS::TransformComponent& right) noexcept
		{
			return std::memcmp(&left, &right, sizeof(left)) == 0;
		}

		ECS::TransformComponent Blend(const ECS::TransformComponent& from, const ECS::TransformComponent& to, float t)
		{
			ECS::TransformComponent result = to;
			result.Position = from.Position + (to.Position - from.Position) * t;
			result.Scale = from.Scale + (to.Scale - from.Scale) * t;
			// Most things only turn about the vertical: the blend is then the angle's, the short way round.
			if (from.Rotation.X == to.Rotation.X && from.Rotation.Y == to.Rotation.Y)
			{
				const float turned = std::remainder(to.Rotation.Z - from.Rotation.Z, 2.0f * std::numbers::pi_v<float>);
				result.Rotation.Z = to.Rotation.Z - turned * (1.0f - t);
				return result;
			}
			result.Rotation = EulerFromQuat(Nlerp(QuatFromEuler(from.Rotation), QuatFromEuler(to.Rotation), t), to.Rotation);
			return result;
		}
	}

	template<typename Function>
	void TransformInterpolator::ForEachMoving(Scene& scene, Function&& function)
	{
		const auto access = scene.GetAccess();
		access.View<const ECS::InterpolateComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::InterpolateComponent&, const ECS::TransformComponent& transform)
			{
				function(entity, transform);
			});
		// Dynamic and kinematic bodies and movers are interpolated without the tag (FD-32, FD-47).
		access.View<const ECS::RigidBodyComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::RigidBodyComponent& body, const ECS::TransformComponent& transform)
			{
				if (body.Motion != ECS::MotionType::Static && !access.TryGet<const ECS::InterpolateComponent>(entity))
					function(entity, transform);
			});
		access.View<const ECS::MoverComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::MoverComponent&, const ECS::TransformComponent& transform)
			{
				if (!access.TryGet<const ECS::InterpolateComponent>(entity))
					function(entity, transform);
			});
	}

	void TransformInterpolator::Clear() noexcept
	{
		m_Entries.clear();
		m_SlotOfIndex.clear();
	}

	TransformInterpolator::Entry& TransformInterpolator::Find(ECS::Entity entity)
	{
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		if (index >= m_SlotOfIndex.size())
			m_SlotOfIndex.resize(index + 1, NoSlot);
		auto& slot = m_SlotOfIndex[index];
		if (slot == NoSlot || m_Entries[slot].Target != entity)
		{
			slot = static_cast<std::uint32_t>(m_Entries.size());
			m_Entries.emplace_back().Target = entity;
		}
		return m_Entries[slot];
	}

	void TransformInterpolator::BeforeStep(Scene& scene)
	{
		ForEachMoving(scene, [&](ECS::Entity entity, const ECS::TransformComponent& transform)
			{
				auto& entry = Find(entity);
				entry.Previous = transform;
				entry.HasPrevious = true;
				entry.Seen = true;
			});
	}

	void TransformInterpolator::AfterSteps(Scene& scene)
	{
		for (auto& entry : m_Entries)
			entry.Seen = false;
		ForEachMoving(scene, [&](ECS::Entity entity, const ECS::TransformComponent& transform)
			{
				auto& entry = Find(entity);
				entry.Current = transform;
				entry.HasCurrent = true;
				// A new entity has nothing to blend from yet.
				if (!entry.HasPrevious)
				{
					entry.Previous = transform;
					entry.HasPrevious = true;
				}
				entry.Seen = true;
			});
		for (std::uint32_t slot = 0; slot < m_Entries.size();)
		{
			if (m_Entries[slot].Seen)
			{
				++slot;
				continue;
			}
			// The last one takes its place; an index used again already points at its new entity's entry.
			auto& gone = m_SlotOfIndex[ECS::Detail::EntityAccess::Index(m_Entries[slot].Target)];
			if (gone == slot)
				gone = NoSlot;
			const auto last = static_cast<std::uint32_t>(m_Entries.size() - 1);
			if (slot != last)
			{
				auto& moved = m_SlotOfIndex[ECS::Detail::EntityAccess::Index(m_Entries[last].Target)];
				if (moved == last)
					moved = slot;
				m_Entries[slot] = m_Entries[last];
			}
			m_Entries.pop_back();
		}
	}

	template<typename Function>
	void TransformInterpolator::ForEachEntry(JobSystem* workers, const Function& function)
	{
		const std::span entries = m_Entries;
		const auto run = [&](std::uint32_t chunk) noexcept
		{
			const auto first = std::size_t{ chunk } * Chunk;
			for (auto& entry : entries.subspan(first, std::min<std::size_t>(Chunk, entries.size() - first)))
				function(entry);
		};
		const auto chunks = static_cast<std::uint32_t>((entries.size() + Chunk - 1) / Chunk);
		if (workers)
			workers->ParallelFor(chunks, run);
		else
			for (std::uint32_t chunk = 0; chunk < chunks; ++chunk)
				run(chunk);
	}

	bool TransformInterpolator::Apply(Scene& scene, float alpha, JobSystem* workers)
	{
		std::atomic<bool> written = false;
		const auto access = scene.GetAccess();
		ForEachEntry(workers, [&](Entry& entry)
		{
			entry.Applied = false;
			if (!entry.HasCurrent || Same(entry.Previous, entry.Current))
				return;
			const auto* live = access.TryGet<const ECS::TransformComponent>(entry.Target);
			// Moved after the steps: drawn where it is, and blended from there after the next step.
			if (!live || !Same(*live, entry.Current))
			{
				entry.Previous = entry.Current = live ? *live : entry.Current;
				return;
			}
			entry.Applied = access.Write(entry.Target, Blend(entry.Previous, entry.Current, alpha));
			if (entry.Applied)
				written.store(true, std::memory_order_relaxed);
		});
		return written;
	}

	void TransformInterpolator::Restore(Scene& scene, JobSystem* workers)
	{
		const auto access = scene.GetAccess();
		ForEachEntry(workers, [&](Entry& entry)
		{
			if (entry.Applied)
				access.Write(entry.Target, entry.Current);
			entry.Applied = false;
		});
	}

	void TransformInterpolator::Snap() noexcept
	{
		for (auto& entry : m_Entries)
			if (entry.HasCurrent)
				entry.Previous = entry.Current;
	}
}
