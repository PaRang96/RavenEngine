#include "Scene/TransformInterpolator.hpp"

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

		// The rotation of a matrix's upper 3x3 once its scale is divided out; a mirror flips the first axis.
		Quat RotationOf(const Mat4& place, Vec3& scale) noexcept
		{
			const Vec3 x{ place(0, 0), place(1, 0), place(2, 0) }, y{ place(0, 1), place(1, 1), place(2, 1) },
				z{ place(0, 2), place(1, 2), place(2, 2) };
			scale = { std::sqrt(Dot(x, x)), std::sqrt(Dot(y, y)), std::sqrt(Dot(z, z)) };
			if (Dot(Cross(x, y), z) < 0.0f)
				scale.X = -scale.X;
			const auto unit = [](Vec3 axis, float length) { return length != 0.0f ? axis * (1.0f / length) : Vec3{}; };
			const Vec3 a = unit(x, scale.X), b = unit(y, scale.Y), c = unit(z, scale.Z);
			// Shepperd's method on the columns a, b and c.
			const float trace = a.X + b.Y + c.Z;
			Quat q;
			if (trace > 0.0f)
			{
				const float s = std::sqrt(trace + 1.0f) * 2.0f;
				q = { (b.Z - c.Y) / s, (c.X - a.Z) / s, (a.Y - b.X) / s, 0.25f * s };
			}
			else if (a.X > b.Y && a.X > c.Z)
			{
				const float s = std::sqrt(1.0f + a.X - b.Y - c.Z) * 2.0f;
				q = { 0.25f * s, (b.X + a.Y) / s, (c.X + a.Z) / s, (b.Z - c.Y) / s };
			}
			else if (b.Y > c.Z)
			{
				const float s = std::sqrt(1.0f + b.Y - a.X - c.Z) * 2.0f;
				q = { (b.X + a.Y) / s, 0.25f * s, (c.Y + b.Z) / s, (c.X - a.Z) / s };
			}
			else
			{
				const float s = std::sqrt(1.0f + c.Z - a.X - b.Y) * 2.0f;
				q = { (c.X + a.Z) / s, (c.Y + b.Z) / s, 0.25f * s, (a.Y - b.X) / s };
			}
			return q;
		}
	}

	Mat4 BlendPlaces(const Mat4& from, const Mat4& to, float alpha) noexcept
	{
		Vec3 fromScale, toScale;
		const Quat a = RotationOf(from, fromScale), b = RotationOf(to, toScale);
		const Quat q = Nlerp(a, b, alpha);
		const Vec3 scale = fromScale + (toScale - fromScale) * alpha;
		const float x = q.X, y = q.Y, z = q.Z, w = q.W;
		const float rotation[3][3]
		{
			{ 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w) },
			{ 2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
			{ 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) },
		};
		const float scales[3]{ scale.X, scale.Y, scale.Z };
		Mat4 result = Mat4::Identity();
		for (std::size_t row = 0; row < 3; ++row)
		{
			for (std::size_t column = 0; column < 3; ++column)
				result(row, column) = rotation[row][column] * scales[column];
			result(row, 3) = from(row, 3) + (to(row, 3) - from(row, 3)) * alpha;
		}
		return result;
	}

	template<typename Function>
	void TransformInterpolator::ForEachMoving(Scene& scene, const ParallelWork& parallel, Function&& function)
	{
		const auto access = scene.GetAccess();
		// Entities with an entry are written where they are, many at once; the others get one afterwards, in run order.
		const auto visit = [&](const auto& view, const auto& moves)
		{
			m_Added.resize(std::max<std::size_t>(m_Added.size(), view.CountRuns()));
			for (auto& added : m_Added)
				added.clear();
			view.EachInParallel(parallel, [&](std::uint32_t run, ECS::Entity entity, const auto& kind,
				const ECS::TransformComponent& transform)
				{
					if (!moves(entity, kind))
						return;
					if (auto* entry = FindExisting(entity))
						function(*entry, transform);
					else
						m_Added[run].emplace_back(entity, transform);
				});
			for (const auto& added : m_Added)
				for (const auto& [entity, transform] : added)
					function(Find(entity), transform);
		};
		visit(access.View<const ECS::InterpolateComponent, const ECS::TransformComponent>(),
			[](ECS::Entity, const ECS::InterpolateComponent&) { return true; });
		// Dynamic and kinematic bodies and movers are interpolated without the tag (FD-32, FD-47).
		visit(access.View<const ECS::RigidBodyComponent, const ECS::TransformComponent>(),
			[&](ECS::Entity entity, const ECS::RigidBodyComponent& body)
			{
				return body.Motion != ECS::MotionType::Static && !access.TryGet<const ECS::InterpolateComponent>(entity);
			});
		visit(access.View<const ECS::MoverComponent, const ECS::TransformComponent>(),
			[&](ECS::Entity entity, const ECS::MoverComponent&)
			{
				return !access.TryGet<const ECS::InterpolateComponent>(entity);
			});
	}

	void TransformInterpolator::Clear() noexcept
	{
		m_Entries.clear();
		m_SlotOfIndex.clear();
		++m_Revision;
		++m_Members;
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
			++m_Members;
		}
		return m_Entries[slot];
	}

	TransformInterpolator::Entry* TransformInterpolator::FindExisting(ECS::Entity entity) noexcept
	{
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		if (index >= m_SlotOfIndex.size() || m_SlotOfIndex[index] == NoSlot)
			return nullptr;
		auto& entry = m_Entries[m_SlotOfIndex[index]];
		return entry.Target == entity ? &entry : nullptr;
	}

	void TransformInterpolator::BeforeStep(Scene& scene, JobSystem* workers)
	{
		ForEachMoving(scene, ParallelWork(workers), [](Entry& entry, const ECS::TransformComponent& transform)
			{
				entry.Previous = transform;
				entry.HasPrevious = true;
				entry.Seen = true;
			});
	}

	void TransformInterpolator::AfterSteps(Scene& scene, JobSystem* workers)
	{
		for (auto& entry : m_Entries)
			entry.Seen = false;
		// An entry made before a step that failed finishes its first one now: who follows the entries finds it then.
		std::atomic<bool> finished = false;
		ForEachMoving(scene, ParallelWork(workers), [&finished](Entry& entry, const ECS::TransformComponent& transform)
			{
				entry.Current = transform;
				if (!entry.HasCurrent)
					finished.store(true, std::memory_order_relaxed);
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
			++m_Members;
		}
		if (finished.load(std::memory_order_relaxed))
			++m_Members;
		++m_Revision;
	}

	void TransformInterpolator::Snap() noexcept
	{
		bool changed = false;
		for (auto& entry : m_Entries)
			if (entry.HasCurrent && std::memcmp(&entry.Previous, &entry.Current, sizeof(entry.Current)) != 0)
			{
				entry.Previous = entry.Current;
				changed = true;
			}
		m_Revision += changed ? 1 : 0;
	}
}
