#include "Physics/CrowdMovers.hpp"

#include "Core/JobSystem.hpp"
#include "Physics/PresentationCheck.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <format>
#include <new>
#include <span>
#include <thread>
#include <utility>

namespace Raven::Physics
{
	namespace
	{
		using Pool = ECS::Detail::PoolView;

		// Units, and unit searches, one worker takes at a time.
		constexpr std::uint32_t Chunk = 64;
		constexpr std::uint32_t SearchChunk = 64;
		// The cells units find their neighbours in, unless units are so wide that they reach further, and the wider ones
		// of the searches, which look over metres.
		constexpr float NearCell = 1.25f;
		constexpr float SearchCell = 2.5f;
		// How fast a unit changes its velocity, in m/s^2.
		constexpr float Acceleration = 20.0f;
		// The gap moving units like to keep from others, and how fast they step aside for it.
		constexpr float Comfort = 0.25f;
		constexpr float StepAside = 1.5f;
		// How strongly it goes round one it would run into, and how nearly straight ahead that one is when both keep to
		// their right, so that groups that meet pass each other in lanes.
		constexpr float GoRound = 0.7f;
		constexpr float HeadOn = 0.25f;
		// How many of those around it a unit takes care not to walk into: more do not fit round one of its own size.
		constexpr std::size_t MostNear = 12;
		// The share of its speed a walking unit keeps against one that makes way for it.
		constexpr float Shove = 0.5f;
		// The share of an overlap undone each step, by both units together, and the overlap left alone, so that a
		// standing crowd comes to rest.
		constexpr float Untangle = 0.6f;
		constexpr float Slack = 0.01f;
		// The most a unit is pushed in one step, in metres.
		constexpr float MostPush = 0.1f;
		// Slower than this, a unit that wants to stand stands.
		constexpr float Standing = 0.05f;
		// How far below its feet a walking unit still finds the ground, as on stairs.
		constexpr float StepDown = 0.5f;
		constexpr float Gravity = 9.81f;
		// A unit this close to its place has arrived; it slows down over the last part.
		constexpr float ArriveWithin = 0.15f;
		constexpr float SlowWithin = 0.6f;
		// An arrived unit pushed further than this walks back.
		constexpr float ReturnBeyond = 0.75f;
		// A unit this near its place makes way for its own side's units with further to walk by more than ArriveWithin: one
		// that has arrived for any that has not, and one that walks back after a push for one passing through a standing
		// block, which would otherwise be met by those it pushed aside (docs/CrowdsDesign.md, section 20).
		constexpr float YieldWithin = 2.0f;
		// Each unit looks again whether the straight way to its place is open once in this many steps.
		constexpr std::uint32_t LookEvery = 16;
		// How far from a goal in an obstacle the ground it stands for may be, and how far a unit inside an obstacle
		// looks for a way out, in metres, and how fast it gets there.
		constexpr float GoalReach = 8.0f;
		constexpr float EscapeReach = 2.0f;
		constexpr float EscapeSpeed = 4.0f;

		std::uint32_t IndexOf(ECS::Entity entity) noexcept { return ECS::Detail::EntityAccess::Index(entity); }

		bool IsFinite(Vec3 value) noexcept
		{
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		bool SameVector(Vec3 left, Vec3 right) noexcept
		{
			return left.X == right.X && left.Y == right.Y && left.Z == right.Z;
		}

		// Whether a cell's ground is one for these feet: not the top of a wall or a roof they are inside or below.
		bool IsGroundOf(const WalkGrid& grid, std::uint32_t cell, float feet) noexcept
		{
			const auto& at = grid.At(cell);
			const float rise = (std::abs(at.RiseX) + std::abs(at.RiseY)) * 0.5f * grid.GetCellSize();
			return (at.Flags & WalkGrid::Walkable) && at.Height - rise <= feet + 2.0f * WalkGrid::MaxStep;
		}

		// Why a unit cannot take part; null when it can. Static text: the workers ask for every unit.
		const char* FindProblem(const ECS::MoverComponent& mover, Vec3 position, bool body) noexcept
		{
			if (body)
				return "a mover cannot also have a ColliderComponent or RigidBodyComponent";
			if (mover.Layer >= ECS::PhysicsLayerCount)
				return "its Layer is not below the number of physics layers";
			if (!(mover.Radius > 0.0f) || !std::isfinite(mover.Radius) || !(mover.HalfHeight >= 0.0f) || !std::isfinite(mover.HalfHeight))
				return "a mover needs a positive, finite Radius and a HalfHeight of zero or more";
			if (!(mover.MaxSpeed >= 0.0f) || !std::isfinite(mover.MaxSpeed) || !std::isfinite(mover.GravityScale))
				return "MaxSpeed must be zero or more and GravityScale finite";
			if (!IsFinite(mover.DesiredVelocity) || !IsFinite(mover.Velocity) || !IsFinite(mover.ClipVelocity) ||
				!IsFinite(position))
				return "DesiredVelocity, Velocity, ClipVelocity and Position must be finite";
			return nullptr;
		}

		template<typename Body>
		void ForChunks(JobSystem& workers, std::uint32_t count, std::uint32_t chunk, const Body& body)
		{
			workers.ParallelFor((count + chunk - 1) / chunk, [&](std::uint32_t index) noexcept
			{
				const auto end = std::min(count, (index + 1) * chunk);
				for (auto item = index * chunk; item < end; ++item)
					body(item);
			});
		}
	}

	std::int32_t CrowdMovers::Near::Cell(float value) const noexcept
	{
		// Bounded, so the conversion is defined for any finite place.
		return static_cast<std::int32_t>(std::clamp(std::floor(value / CellSize), -1.0e9f, 1.0e9f));
	}

	std::uint32_t CrowdMovers::Near::Bucket(std::int32_t x, std::int32_t y) const noexcept
	{
		// Neighbours along X share a stretch of memory.
		return (static_cast<std::uint32_t>(x) + static_cast<std::uint32_t>(y) * 0x9E3779B1u) & Mask;
	}

	template<typename Function>
	void CrowdMovers::Near::ForEach(std::int32_t x, std::int32_t y, std::uint32_t layers, Function&& visit) const
	{
		const auto bucket = Bucket(x, y);
		if (!(Layers[bucket] & layers))
			return;
		for (auto index = Starts[bucket]; index < Starts[bucket + 1]; ++index)
		{
			const auto& body = Sorted[index];
			// Other cells can share the bucket.
			if (body.CellX == x && body.CellY == y && (body.Layers & layers))
				visit(body);
		}
	}

	void CrowdMovers::Near::Reserve(std::size_t count, float cellSize)
	{
		CellSize = cellSize;
		const auto buckets = std::bit_ceil(std::max<std::uint32_t>(64, static_cast<std::uint32_t>(count) * 2));
		Mask = buckets - 1;
		Starts.resize(std::size_t{ buckets } + 2);
		Layers.resize(buckets);
		Sorted.resize(count);
	}

	void CrowdMovers::Near::Fill(std::vector<Body>& bodies) noexcept
	{
		// On one thread: 10,000 bodies take about as long as waking the workers.
		std::uint32_t next = 0;
		for (auto& body : bodies)
		{
			body.Index = next++;
			body.CellX = Cell(body.X);
			body.CellY = Cell(body.Y);
			body.Bucket = Bucket(body.CellX, body.CellY);
		}
		// Counted from the second entry on, so that placing each body leaves Starts right without a second array.
		std::ranges::fill(Starts, 0u);
		std::ranges::fill(Layers, 0u);
		for (const auto& body : bodies)
		{
			++Starts[body.Bucket + 2];
			Layers[body.Bucket] |= body.Layers;
		}
		for (std::size_t index = 2; index < Starts.size(); ++index)
			Starts[index] += Starts[index - 1];
		for (const auto& body : bodies)
			Sorted[Starts[body.Bucket + 1]++] = body;
	}

	void CrowdMovers::Clear() noexcept
	{
		JoinQueries();
		m_Members.clear();
		m_IsMember.clear();
		m_Plans.clear();
		m_Before.clear();
		m_After.clear();
		m_ObstacleEntities.clear();
		m_QueriesBuilt = false;
		m_Searched = false;
		m_Paths.Clear();
		m_Rejected = 0;
		m_Step = 0;
		m_Problems.clear();
	}

	void CrowdMovers::Sync(Scene& scene, ECS::Registry& registry, const Pools& pools, std::span<const ECS::LifecycleEntry> entries,
		bool rebuild, std::vector<ECS::LifecycleEntry>& left)
	{
		m_Added.clear();
		if (rebuild)
		{
			m_Members.clear();
			m_IsMember.clear();
		}
		const auto isMember = [&](ECS::Entity entity)
		{
			const auto index = IndexOf(entity);
			return index < m_IsMember.size() && m_IsMember[index] != 0;
		};
		// Units that are gone, or whose index another entity has taken.
		bool check = false;
		for (const auto& entry : entries)
			if (isMember(entry.Target))
			{
				check = true;
				break;
			}
		if (check)
			std::erase_if(m_Members, [&](const Member& member)
			{
				const bool stays = registry.IsAlive(member.Entity) && scene.Owns(member.Entity) &&
					pools.Movers.Find(member.Entity) != Pool::NoIndex && pools.Transforms.Find(member.Entity) != Pool::NoIndex;
				if (!stays)
					m_IsMember[IndexOf(member.Entity)] = 0;
				return !stays;
			});
		// The backend is a value, so a change of it is found by looking.
		bool leaving = false;
		for (std::uint32_t dense = 0; dense < pools.Movers.Count; ++dense)
		{
			const auto entity = pools.Movers.Entities[dense];
			const bool crowd = pools.Movers.At<const ECS::MoverComponent>(dense).Backend == ECS::MoverBackend::Crowd;
			if (crowd == isMember(entity))
				continue;
			if (!crowd)
			{
				m_IsMember[IndexOf(entity)] = 0;
				ECS::LifecycleEntry entry{};
				entry.Target = entity;
				left.push_back(entry);
				leaving = true;
			}
			else if (scene.Owns(entity) && pools.Transforms.Find(entity) != Pool::NoIndex)
			{
				const auto index = IndexOf(entity);
				if (index >= m_IsMember.size())
					m_IsMember.resize(std::size_t{ index } + 1, 0);
				m_IsMember[index] = 1;
				m_Added.push_back({ scene.GetRef(entity).Id, entity });
				ReportPresentation(scene, registry, entity);
			}
		}
		if (leaving)
			std::erase_if(m_Members, [&](const Member& member) { return !isMember(member.Entity); });
		if (m_Added.empty())
			return;
		const auto earlier = [](const Member& first, const Member& second) { return first.Id < second.Id; };
		std::sort(m_Added.begin(), m_Added.end(), earlier);
		const auto middle = static_cast<std::ptrdiff_t>(m_Members.size());
		m_Members.insert(m_Members.end(), m_Added.begin(), m_Added.end());
		std::inplace_merge(m_Members.begin(), m_Members.begin() + middle, m_Members.end(), earlier);
	}

	void CrowdMovers::Read(const Pools& pools, const WalkGrid& grid, std::uint32_t unit) noexcept
	{
		const auto entity = m_Members[unit].Entity;
		auto& plan = m_Plans[unit];
		auto& body = m_Before[unit];
		plan = {};
		body = {};
		plan.Mover = pools.Movers.Find(entity);
		plan.Transform = pools.Transforms.Find(entity);
		plan.Goal = Pool::NoIndex;
		// Sync has just matched the list to the pools; checked all the same, since a miss would be a wild read.
		if (plan.Mover == Pool::NoIndex || plan.Transform == Pool::NoIndex)
			return;
		const auto& mover = pools.Movers.At<const ECS::MoverComponent>(plan.Mover);
		const auto position = pools.Transforms.At<const ECS::TransformComponent>(plan.Transform).Position;
		const bool solid = pools.Colliders.Find(entity) != Pool::NoIndex || pools.Bodies.Find(entity) != Pool::NoIndex;
		if (FindProblem(mover, position, solid))
			return;
		plan.Valid = true;
		body = { .X = position.X, .Y = position.Y, .VelocityX = mover.Velocity.X, .VelocityY = mover.Velocity.Y,
			.Radius = mover.Radius, .Z = position.Z + MiddleOffset(mover), .Half = mover.HalfHeight + mover.Radius,
			.Layers = 1u << mover.Layer };
		plan.Cell = grid.CellAt(position.X, position.Y);
		if (plan.Cell != WalkGrid::NoCell && !IsGroundOf(grid, plan.Cell, body.Z - body.Half))
			plan.Cell = WalkGrid::NoCell;
		const auto goalIndex = pools.Goals.Find(entity);
		if (goalIndex == Pool::NoIndex)
			return;
		const auto& goal = pools.Goals.At<const ECS::MoverGoalComponent>(goalIndex);
		if (!goal.Active || !IsFinite(goal.Goal) || !IsFinite(goal.Offset))
			return;
		body.Remaining = goal.Arrived ? 0.0f : goal.Remaining < 0.0f ? std::numeric_limits<float>::infinity() : goal.Remaining;
		plan.Goal = goalIndex;
		plan.Direct = goal.Direct;
		plan.KeepsApart = goal.KeepsApart;
		// By persistent ID, so who looks in which step is the same on every run.
		if (plan.Cell != WalkGrid::NoCell && (m_Members[unit].Id + m_Step) % LookEvery == 0)
			plan.Direct = grid.IsOpen(plan.Cell, position.X, position.Y, goal.Goal.X + goal.Offset.X, goal.Goal.Y + goal.Offset.Y);
	}

	void CrowdMovers::Report(Scene& scene, const Pools& pools)
	{
		m_Rejected = 0;
		m_CellSize = NearCell;
		for (std::uint32_t unit = 0; unit < m_Members.size(); ++unit)
		{
			m_CellSize = std::max(m_CellSize, 2.0f * m_Before[unit].Radius + Comfort);
			const auto& member = m_Members[unit];
			if (m_Plans[unit].Valid)
			{
				if (!m_Problems.empty())
					m_Problems.erase(member.Id);
				continue;
			}
			++m_Rejected;
			const auto& plan = m_Plans[unit];
			if (plan.Mover == Pool::NoIndex || plan.Transform == Pool::NoIndex)
				continue;
			const auto* problem = FindProblem(pools.Movers.At<const ECS::MoverComponent>(plan.Mover),
				pools.Transforms.At<const ECS::TransformComponent>(plan.Transform).Position,
				pools.Colliders.Find(member.Entity) != Pool::NoIndex || pools.Bodies.Find(member.Entity) != Pool::NoIndex);
			auto& reported = m_Problems[member.Id];
			if (!problem || reported == problem)
				continue;
			reported = problem;
			Log(LogLevel::Warning, std::format("Crowd mover '{}' stands still: {}", scene.GetLogName(member.Entity), problem));
		}
	}

	void CrowdMovers::ChooseFields(const Pools& pools, const WalkGrid& grid)
	{
		m_Goals.clear();
		// Units of one group follow each other in the list, so the last goal is nearly always the next one's.
		std::size_t last = 0;
		for (auto& plan : m_Plans)
		{
			if (plan.Goal == Pool::NoIndex || plan.Direct || plan.Cell == WalkGrid::NoCell)
				continue;
			const auto& goal = pools.Goals.At<const ECS::MoverGoalComponent>(plan.Goal);
			if (last >= m_Goals.size() || !SameVector(m_Goals[last].Goal, goal.Goal))
			{
				last = static_cast<std::size_t>(std::find_if(m_Goals.begin(), m_Goals.end(),
					[&](const GoalField& known) { return SameVector(known.Goal, goal.Goal); }) - m_Goals.begin());
				if (last == m_Goals.size())
				{
					// Units with goals of their own past the room for fields walk straight; looking each up would cost
					// more than their steps.
					if (m_Goals.size() >= GroupPaths::MaxFields)
						continue;
					const auto cell = grid.NearestWalkable(goal.Goal.X, goal.Goal.Y, GoalReach);
					m_Goals.push_back({ goal.Goal, cell == WalkGrid::NoCell ? GroupPaths::NoField : m_Paths.Find(cell) });
				}
			}
			plan.Field = m_Goals[last].Field;
			if (plan.Field != GroupPaths::NoField)
				m_Paths.Follow(plan.Field, plan.Cell);
		}
	}

	void CrowdMovers::Motion::LimitWish(float maxSpeed) noexcept
	{
		const float squared = WantX * WantX + WantY * WantY;
		if (squared <= maxSpeed * maxSpeed)
			return;
		const float scale = maxSpeed / std::sqrt(squared);
		WantX *= scale;
		WantY *= scale;
	}

	void CrowdMovers::Motion::Accelerate(bool stands, float seconds) noexcept
	{
		const float dx = WantX - Velocity.X, dy = WantY - Velocity.Y;
		const float change = std::sqrt(dx * dx + dy * dy), most = Acceleration * seconds;
		const float scale = change > most ? most / change : 1.0f;
		Velocity.X += dx * scale;
		Velocity.Y += dy * scale;
		if (stands && Velocity.X * Velocity.X + Velocity.Y * Velocity.Y < Standing * Standing)
			Velocity.X = Velocity.Y = 0.0f;
		PushX *= Untangle;
		PushY *= Untangle;
		if (const float push = std::sqrt(PushX * PushX + PushY * PushY); push > MostPush)
		{
			PushX *= MostPush / push;
			PushY *= MostPush / push;
		}
	}

	// Toward its goal: straight when nothing is in the way, else along its group's field.
	void CrowdMovers::SteerToGoal(const Pools& pools, const WalkGrid& grid, const Plan& plan, const Body& own, float maxSpeed,
		Motion& motion) const noexcept
	{
		auto goal = pools.Goals.At<const ECS::MoverGoalComponent>(plan.Goal);
		const auto old = goal;
		const float toX = goal.Goal.X + goal.Offset.X - own.X, toY = goal.Goal.Y + goal.Offset.Y - own.Y;
		const float straight = std::sqrt(toX * toX + toY * toY);
		goal.Direct = plan.Direct;
		goal.Remaining = straight;
		goal.Arrived = straight <= (goal.Arrived ? ReturnBeyond : ArriveWithin);
		float speed = goal.Arrived ? 0.0f : maxSpeed * std::min(1.0f, straight / SlowWithin);
		motion.WantX = straight > 0.0f ? toX / straight : 0.0f;
		motion.WantY = straight > 0.0f ? toY / straight : 0.0f;
		if (!plan.Direct && plan.Field != GroupPaths::NoField && !goal.Arrived)
		{
			if (float x = 0.0f, y = 0.0f; m_Paths.Direction(grid, plan.Field, plan.Cell, own.X, own.Y, x, y))
			{
				motion.WantX = x;
				motion.WantY = y;
				goal.Remaining = std::max(straight, m_Paths.Distance(plan.Field, plan.Cell));
			}
			// No way there at all; before the field is complete it may still be coming.
			else if (m_Paths.IsComplete(plan.Field) && std::isinf(m_Paths.Distance(plan.Field, plan.Cell)))
			{
				goal.Remaining = ECS::MoverGoalComponent::NoWay;
				speed = 0.0f;
			}
		}
		motion.WantX *= speed;
		motion.WantY *= speed;
		if (goal.Direct != old.Direct || goal.Arrived != old.Arrived || goal.Remaining != old.Remaining)
		{
			pools.Goals.At<ECS::MoverGoalComponent>(plan.Goal) = goal;
			pools.Goals.Ticks[plan.Goal] = pools.Tick;
		}
	}

	void CrowdMovers::MindOthers(std::uint32_t unit, float maxSpeed, Motion& motion) const noexcept
	{
		const auto& plan = m_Plans[unit];
		const auto& own = m_Before[unit];
		// The others: overlaps are undone, and a moving unit keeps a gap and does not walk into those ahead.
		const bool stands = motion.WantX == 0.0f && motion.WantY == 0.0f;
		// Only those on their way pass in lanes; fighters would all drift to one side.
		const bool onItsWay = plan.Goal != Pool::NoIndex;
		const float headOn = onItsWay ? HeadOn : 0.0f;
		float asideX = 0.0f, asideY = 0.0f;
		// Someone it must not walk into. A unit on its way squeezes past others, since groups that meet would jam, but not
		// past its own side when it keeps apart. The direction away from them, and how fast it may come nearer.
		struct Neighbour
		{
			float X, Y, Most;
		};
		std::array<Neighbour, MostNear> near;
		std::size_t nearCount = 0;
		// Whether `nearer` makes way for `further`: one of its side near its place for one with clearly further to walk.
		const auto makesWay = [](const Body& nearer, const Body& further)
		{
			return nearer.Layers == further.Layers && nearer.Remaining <= YieldWithin &&
				nearer.Remaining + ArriveWithin < further.Remaining;
		};
		const auto units = static_cast<std::uint32_t>(m_Members.size());
		const auto cellX = m_Near.Cell(own.X), cellY = m_Near.Cell(own.Y);
		for (std::int32_t y = cellY - 1; y <= cellY + 1; ++y)
			for (std::int32_t x = cellX - 1; x <= cellX + 1; ++x)
				m_Near.ForEach(x, y, ~0u, [&](const Body& other)
				{
					if (other.Index == unit)
						return;
					float dx = own.X - other.X, dy = own.Y - other.Y;
					const float touch = own.Radius + other.Radius, squared = dx * dx + dy * dy;
					if (squared >= (touch + Comfort) * (touch + Comfort) || std::abs(own.Z - other.Z) >= own.Half + other.Half)
						return;
					float distance = std::sqrt(squared);
					if (distance > 1.0e-4f)
					{
						dx /= distance;
						dy /= distance;
					}
					else
					{
						// In the same place: apart along a direction both agree on.
						const auto pair = std::min(unit, other.Index) * 2654435761u + std::max(unit, other.Index);
						const float angle = static_cast<float>(pair >> 16) * (6.2831853f / 65536.0f);
						const float side = unit < other.Index ? 1.0f : -1.0f;
						dx = std::cos(angle) * side;
						dy = std::sin(angle) * side;
						distance = 0.0f;
					}
					const bool yields = makesWay(other, own);
					const float overlap = touch - distance;
					if (overlap > Slack)
					{
						// One of the two may give way all of it: a unit to a character, and one at or near its place to one of its
						// side with further to walk.
						const float share = other.Index >= units || makesWay(own, other) ? 1.0f :
							yields ? 0.0f : 0.5f;
						motion.PushX += dx * (overlap - Slack) * share;
						motion.PushY += dy * (overlap - Slack) * share;
					}
					if (stands)
						return;
					const float close = std::min(1.0f, (touch + Comfort - distance) / Comfort);
					// No gap from one that makes way: it is walked into and pushed aside, else a unit slowing over its last
					// part could stand off its place for good, held off by one that stands just inside its own.
					if (!yields)
					{
						asideX += dx * close;
						asideY += dy * close;
					}
					if ((!onItsWay || (plan.KeepsApart && !yields && other.Layers == own.Layers)) && nearCount < near.size())
						near[nearCount++] = { dx, dy,
							std::max(0.0f, (1.0f - close) * maxSpeed - (other.VelocityX * dx + other.VelocityY * dy)) };
					// The part of the wish that runs into the other, less the speed it moves away with.
					const float into = -(motion.WantX * dx + motion.WantY * dy) + (other.VelocityX * dx + other.VelocityY * dy);
					if (into > 0.0f)
					{
						// Along the other's side, whichever way it already goes.
						const float along = motion.WantX * -dy + motion.WantY * dx;
						const float wish = std::sqrt(motion.WantX * motion.WantX + motion.WantY * motion.WantY);
						const float side = along >= -headOn * wish ? 1.0f : -1.0f;
						const float round = GoRound * close * std::min(1.0f, into / std::max(wish, 0.01f)) * side;
						asideX += -dy * round;
						asideY += dx * round;
						const float stop = into * close * (yields ? 1.0f - Shove : 1.0f);
						motion.WantX += dx * stop;
						motion.WantY += dy * stop;
					}
				});
		if (!stands)
		{
			if (const float squared = asideX * asideX + asideY * asideY; squared > 1.0f)
			{
				const float scale = 1.0f / std::sqrt(squared);
				asideX *= scale;
				asideY *= scale;
			}
			motion.WantX += asideX * std::min(StepAside, maxSpeed);
			motion.WantY += asideY * std::min(StepAside, maxSpeed);
			motion.LimitWish(maxSpeed);
			// Going round one may lead into the next. In a crush those small steps would add up, rank by rank, until units
			// stand inside each other. Twice, since turning from one may turn it to another.
			for (int pass = 0; pass < 2; ++pass)
				for (const auto& other : std::span(near).first(nearCount))
					if (const float into = -(motion.WantX * other.X + motion.WantY * other.Y); into > other.Most)
					{
						motion.WantX += other.X * (into - other.Most);
						motion.WantY += other.Y * (into - other.Most);
					}
		}
	}

	void CrowdMovers::Walk(const WalkGrid& grid, const Body& own, float seconds, Motion& motion) noexcept
	{
		// The move, in parts shorter than half a cell, so a fast unit cannot jump over a wall.
		float x = own.X, y = own.Y;
		auto cell = motion.Cell;
		const float moveX = motion.Velocity.X * seconds + motion.PushX, moveY = motion.Velocity.Y * seconds + motion.PushY;
		if (cell == WalkGrid::NoCell)
		{
			// Inside an obstacle or beyond the ground's edge: out by the shortest way, else on as it is, falling.
			if (const auto way = grid.NearestWalkable(x, y, EscapeReach, own.Z - own.Half + WalkGrid::MaxStep); way != WalkGrid::NoCell)
			{
				const float dx = grid.MiddleX(way) - x, dy = grid.MiddleY(way) - y;
				const float distance = std::sqrt(dx * dx + dy * dy), step = std::min(EscapeSpeed * seconds, distance);
				x += distance > 0.0f ? dx / distance * step : 0.0f;
				y += distance > 0.0f ? dy / distance * step : 0.0f;
				motion.Velocity.X = motion.Velocity.Y = 0.0f;
				cell = way;
			}
			else
			{
				x += moveX;
				y += moveY;
			}
		}
		else if (moveX != 0.0f || moveY != 0.0f)
		{
			const float length = std::sqrt(moveX * moveX + moveY * moveY);
			// Bounded: a speed no unit has would otherwise take this step forever.
			const auto parts = static_cast<int>(std::clamp(std::ceil(length / (0.5f * grid.GetCellSize())), 1.0f, 64.0f));
			const float part = std::min(1.0f / static_cast<float>(parts), 0.5f * grid.GetCellSize() / length);
			for (int index = 0; index < parts; ++index)
			{
				float nextX = x + moveX * part, nextY = y + moveY * part;
				grid.KeepOut(cell, own.Radius, nextX, nextY);
				const auto next = grid.CellAt(nextX, nextY);
				// Pressed into a corner from two sides: it stays.
				if (next == WalkGrid::NoCell || !grid.CanStep(cell, next))
					break;
				x = nextX;
				y = nextY;
				cell = next;
			}
			// What a wall stopped is gone from the velocity too, so clips and those behind see a unit that stands.
			const float wentX = (x - own.X - motion.PushX) / seconds, wentY = (y - own.Y - motion.PushY) / seconds;
			if (std::abs(wentX) < std::abs(motion.Velocity.X))
				motion.Velocity.X = motion.Velocity.X * wentX > 0.0f ? wentX : 0.0f;
			if (std::abs(wentY) < std::abs(motion.Velocity.Y))
				motion.Velocity.Y = motion.Velocity.Y * wentY > 0.0f ? wentY : 0.0f;
		}
		motion.X = x;
		motion.Y = y;
		motion.Cell = cell;
	}

	void CrowdMovers::Settle(const WalkGrid& grid, const Body& own, bool onGround, float gravityScale, float seconds, Motion& motion) noexcept
	{
		// Its feet: on the ground, or falling to it.
		motion.Feet = own.Z - own.Half;
		const float height = motion.Cell == WalkGrid::NoCell ? 0.0f : grid.HeightIn(motion.Cell, motion.X, motion.Y);
		if (motion.Cell != WalkGrid::NoCell && (motion.Feet <= height || (onGround && motion.Feet - height <= StepDown)))
		{
			motion.Feet = height;
			motion.Velocity.Z = 0.0f;
			motion.Ground = ECS::MoverGround::OnGround;
			const auto& at = grid.At(motion.Cell);
			const float scale = 1.0f / std::sqrt(1.0f + at.RiseX * at.RiseX + at.RiseY * at.RiseY);
			motion.GroundNormal = { -at.RiseX * scale, -at.RiseY * scale, scale };
		}
		else
		{
			motion.Velocity.Z -= Gravity * gravityScale * seconds;
			motion.Feet += motion.Velocity.Z * seconds;
			if (motion.Cell != WalkGrid::NoCell && motion.Feet < height)
				motion.Feet = height;
		}
	}

	void CrowdMovers::Move(const Pools& pools, const WalkGrid& grid, std::uint32_t unit, float seconds) noexcept
	{
		const auto& plan = m_Plans[unit];
		const auto& own = m_Before[unit];
		auto& after = m_After[unit];
		after = own;
		if (!plan.Valid)
			return;
		const auto& mover = pools.Movers.At<const ECS::MoverComponent>(plan.Mover);
		Motion motion{ .WantX = mover.DesiredVelocity.X, .WantY = mover.DesiredVelocity.Y, .Velocity = mover.Velocity, .Cell = plan.Cell };
		if (plan.Goal != Pool::NoIndex)
			SteerToGoal(pools, grid, plan, own, mover.MaxSpeed, motion);
		motion.LimitWish(mover.MaxSpeed);
		const bool stands = motion.WantX == 0.0f && motion.WantY == 0.0f;
		MindOthers(unit, mover.MaxSpeed, motion);
		motion.Accelerate(stands, seconds);
		if (mover.ClipShare > 0.0f)
		{
			motion.Velocity.X = motion.Velocity.X * (1.0f - mover.ClipShare) + mover.ClipVelocity.X;
			motion.Velocity.Y = motion.Velocity.Y * (1.0f - mover.ClipShare) + mover.ClipVelocity.Y;
		}
		Walk(grid, own, seconds, motion);
		Settle(grid, own, mover.Ground == ECS::MoverGround::OnGround, mover.GravityScale, seconds, motion);

		after.X = motion.X;
		after.Y = motion.Y;
		after.Z = motion.Feet + own.Half;
		after.VelocityX = motion.Velocity.X;
		after.VelocityY = motion.Velocity.Y;
		// Only what changed is written, so a standing unit costs the rest of the frame nothing.
		const Vec3 position{ motion.X, motion.Y, motion.Feet + own.Half - MiddleOffset(mover) };
		if (auto& transform = pools.Transforms.At<ECS::TransformComponent>(plan.Transform); !SameVector(transform.Position, position))
		{
			transform.Position = position;
			pools.Transforms.Ticks[plan.Transform] = pools.Tick;
		}
		if (!SameVector(mover.Velocity, motion.Velocity) || mover.Ground != motion.Ground ||
			!SameVector(mover.GroundNormal, motion.GroundNormal) || mover.ClipShare != 0.0f)
		{
			auto& written = pools.Movers.At<ECS::MoverComponent>(plan.Mover);
			written.Velocity = motion.Velocity;
			written.Ground = motion.Ground;
			written.GroundNormal = motion.GroundNormal;
			written.ClipVelocity = {};
			written.ClipShare = 0.0f;
			pools.Movers.Ticks[plan.Mover] = pools.Tick;
		}
	}

	void CrowdMovers::Update(Scene& scene, const Pools& pools, const WalkGrid& grid, bool changed, std::span<const Obstacle> obstacles,
		float seconds, JobSystem& workers)
	{
		JoinQueries();
		m_QueriesBuilt = false;
		const auto units = static_cast<std::uint32_t>(m_Members.size());
		++m_Step;
		m_Plans.resize(units);
		m_Before.resize(units + obstacles.size());
		m_ObstacleEntities.clear();
		ForChunks(workers, units, Chunk, [&](std::uint32_t unit) noexcept { Read(pools, grid, unit); });
		Report(scene, pools);
		for (std::size_t index = 0; index < obstacles.size(); ++index)
		{
			const auto& obstacle = obstacles[index];
			m_Before[units + index] = { .X = obstacle.Position.X, .Y = obstacle.Position.Y, .VelocityX = obstacle.Velocity.X,
				.VelocityY = obstacle.Velocity.Y, .Radius = obstacle.Radius, .Z = obstacle.Position.Z,
				.Half = obstacle.HalfHeight + obstacle.Radius, .Layers = 1u << obstacle.Layer };
			m_CellSize = std::max(m_CellSize, 2.0f * obstacle.Radius + Comfort);
			m_ObstacleEntities.push_back(obstacle.Entity);
		}
		m_After = m_Before;
		if (units == 0)
			return;
		m_Paths.Begin(grid, changed);
		if (!grid.IsEmpty())
			ChooseFields(pools, grid);
		m_Near.Build(m_Before, m_CellSize);
		ForChunks(workers, units, Chunk, [&](std::uint32_t unit) noexcept { Move(pools, grid, unit, seconds); });
		m_Paths.StartGrowing(grid, workers);
		// The game's searches come after the rest of the physics step, so a worker builds their grid meanwhile; only for a
		// game that searched on the last step, since one that never searches needs no grid.
		if (!std::exchange(m_Searched, false))
			return;
		m_Queries.Reserve(m_After.size(), std::max(m_CellSize, SearchCell));
		m_QueryWorkers = &workers;
		m_QueriesPending.store(1, std::memory_order_relaxed);
		try
		{
			workers.Submit([](void* context, std::uint32_t) noexcept
			{
				auto& crowd = *static_cast<CrowdMovers*>(context);
				crowd.m_Queries.Fill(crowd.m_After);
				// JoinQueries' last look at this object is the count, so nothing here may follow it.
				crowd.m_QueriesPending.store(0, std::memory_order_release);
			}, this);
		}
		catch (...)
		{
			// Not queued: the first search builds the grid itself.
			m_QueriesPending.store(0, std::memory_order_relaxed);
			throw;
		}
		m_QueriesBuilt = true;
	}

	void CrowdMovers::JoinQueries() noexcept
	{
		// Usually long done: it ran while the step went on. Queued, it runs here.
		while (m_QueriesPending.load(std::memory_order_acquire) != 0)
			if (!m_QueryWorkers->RunOne())
				std::this_thread::yield();
	}

	void CrowdMovers::BuildQueries()
	{
		m_Searched = true;
		JoinQueries();
		if (m_QueriesBuilt)
			return;
		m_Queries.Build(m_After, std::max(m_CellSize, SearchCell));
		m_QueriesBuilt = true;
	}

	void CrowdMovers::FindNearest(std::span<const UnitSearch> searches, std::vector<UnitHit>& hits, JobSystem& workers)
	{
		hits.assign(searches.size(), {});
		if (m_After.empty())
			return;
		BuildQueries();
		const auto units = static_cast<std::uint32_t>(m_Members.size());
		ForChunks(workers, static_cast<std::uint32_t>(searches.size()), SearchChunk, [&](std::uint32_t index) noexcept
		{
			const auto& search = searches[index];
			if (!IsFinite(search.Position) || !(search.Range > 0.0f))
				return;
			const float range = std::min(search.Range, MaxUnitSearchRange);
			const auto middleX = m_Queries.Cell(search.Position.X), middleY = m_Queries.Cell(search.Position.Y);
			const auto rings = static_cast<std::int32_t>(std::ceil(range / m_Queries.CellSize));
			float best = range * range;
			auto found = ~0u;
			const auto look = [&](std::int32_t x, std::int32_t y)
			{
				m_Queries.ForEach(x, y, search.Layers, [&](const Body& body)
				{
					const float dx = body.X - search.Position.X, dy = body.Y - search.Position.Y, squared = dx * dx + dy * dy;
					// Equally near: the smaller persistent ID, whatever the grid's order.
					if (squared > best || (squared == best && body.Index >= found))
						return;
					const auto entity = body.Index < units ? m_Members[body.Index].Entity : m_ObstacleEntities[body.Index - units];
					if (entity == search.Ignore)
						return;
					best = squared;
					found = body.Index;
				});
			};
			for (std::int32_t ring = 0; ring <= rings; ++ring)
			{
				// Everything in this ring is at least this far away.
				const float nearest = static_cast<float>(ring - 1) * m_Queries.CellSize;
				if (ring > 1 && nearest * nearest > best)
					break;
				for (std::int32_t y = -ring; y <= ring; ++y)
					for (std::int32_t x = -ring; x <= ring; x += std::abs(y) == ring || x == ring ? 1 : 2 * ring)
						look(middleX + x, middleY + y);
			}
			if (found == ~0u)
				return;
			const auto entity = found < units ? m_Members[found].Entity : m_ObstacleEntities[found - units];
			hits[index] = { entity, std::sqrt(best) };
		});
	}

	void CrowdMovers::FindInRange(std::span<const UnitSearch> searches, std::vector<UnitHit>& hits, std::vector<std::uint32_t>& starts,
		JobSystem& workers)
	{
		hits.clear();
		starts.assign(searches.size() + 1, 0);
		if (m_After.empty() || searches.empty())
			return;
		BuildQueries();
		const auto units = static_cast<std::uint32_t>(m_Members.size());
		const auto count = static_cast<std::uint32_t>(searches.size());
		const auto chunks = (count + SearchChunk - 1) / SearchChunk;
		if (m_ChunkHits.size() < chunks)
			m_ChunkHits.resize(chunks);
		std::atomic<bool> failed = false;
		workers.ParallelFor(chunks, [&](std::uint32_t chunk) noexcept
		{
			auto& own = m_ChunkHits[chunk];
			own.clear();
			// Hits grow a list, which can run out of memory on a worker; the caller throws for it below.
			try
			{
				std::vector<std::uint32_t> indices;
				for (auto index = chunk * SearchChunk; index < std::min(count, (chunk + 1) * SearchChunk); ++index)
				{
					const auto& search = searches[index];
					if (!IsFinite(search.Position) || !(search.Range > 0.0f))
						continue;
					const float range = std::min(search.Range, MaxUnitSearchRange);
					indices.clear();
					for (auto y = m_Queries.Cell(search.Position.Y - range); y <= m_Queries.Cell(search.Position.Y + range); ++y)
						for (auto x = m_Queries.Cell(search.Position.X - range); x <= m_Queries.Cell(search.Position.X + range); ++x)
							m_Queries.ForEach(x, y, search.Layers, [&](const Body& body)
							{
								const float dx = body.X - search.Position.X, dy = body.Y - search.Position.Y;
								if (dx * dx + dy * dy <= range * range)
									indices.push_back(body.Index);
							});
					// Units are numbered by persistent ID.
					std::sort(indices.begin(), indices.end());
					for (const auto body : indices)
					{
						const auto entity = body < units ? m_Members[body].Entity : m_ObstacleEntities[body - units];
						if (entity == search.Ignore)
							continue;
						const float dx = m_After[body].X - search.Position.X, dy = m_After[body].Y - search.Position.Y;
						own.push_back({ entity, std::sqrt(dx * dx + dy * dy) });
						++starts[index + 1];
					}
				}
			}
			catch (...)
			{
				failed = true;
			}
		});
		if (failed)
			throw std::bad_alloc();
		for (std::uint32_t chunk = 0; chunk < chunks; ++chunk)
			hits.insert(hits.end(), m_ChunkHits[chunk].begin(), m_ChunkHits[chunk].end());
		for (std::size_t index = 1; index < starts.size(); ++index)
			starts[index] += starts[index - 1];
	}
}
