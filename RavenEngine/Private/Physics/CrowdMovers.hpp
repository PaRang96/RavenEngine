#pragma once

#include "Physics/GroupPaths.hpp"
#include "Physics/WalkGrid.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Physics/PhysicsQueries.hpp"

#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Raven
{
	class JobSystem;
	class Scene;
}

namespace Raven::Physics
{
	// From a mover's position up to the middle of its capsule.
	inline float MiddleOffset(const ECS::MoverComponent& mover) noexcept
	{
		return mover.Origin == ECS::MoverOrigin::Feet ? mover.HalfHeight + mover.Radius : 0.0f;
	}

	// The crowd backend of MoverComponent (docs/CrowdsDesign.md, CR5): thousands of units on plain arrays and one grid
	// of who is near whom, without a Jolt body each. The components are the only state: every step reads them, moves
	// all units from the places the step began with, and writes its own unit's components, so the order the workers
	// take never shows. Owned by the physics world, which updates it after the character backend.
	class CrowdMovers
	{
	public:
		// Pools borrowed for one step, which makes no structural change, and the tick its writes stamp.
		struct Pools
		{
			ECS::Detail::PoolView Movers;
			ECS::Detail::PoolView Transforms;
			ECS::Detail::PoolView Goals;
			ECS::Detail::PoolView Colliders;
			ECS::Detail::PoolView Bodies;
			std::uint32_t Tick = 0;
		};

		// What units walk around besides each other: a character of the character backend.
		struct Obstacle
		{
			Vec3 Position{};
			Vec3 Velocity{};
			float Radius = 0.0f;
			float HalfHeight = 0.0f;
			// The character's layer and entity, so queries find it too.
			std::uint8_t Layer = 0;
			ECS::Entity Entity;
		};

		CrowdMovers() = default;
		CrowdMovers(const CrowdMovers&) = delete;
		CrowdMovers& operator=(const CrowdMovers&) = delete;
		~CrowdMovers() { JoinQueries(); }

		void Clear() noexcept;
		// Brings the list of units in line with the movers: all of them on a rebuild, otherwise the lifecycle entries
		// and the movers whose backend changed. Movers that left for another backend are added to `left`.
		void Sync(Scene& scene, ECS::Registry& registry, const Pools& pools, std::span<const ECS::LifecycleEntry> entries,
			bool rebuild, std::vector<ECS::LifecycleEntry>& left);
		// One step of every unit. `changed`: the grid is not the last step's.
		void Update(Scene& scene, const Pools& pools, const WalkGrid& grid, bool changed, std::span<const Obstacle> obstacles, float seconds,
			JobSystem& workers);

		// Before the grid changes: the workers may still be reading it.
		void FinishPaths() noexcept { m_Paths.Finish(); }

		bool IsEmpty() const noexcept { return m_Members.empty(); }
		std::uint32_t GetCount() const noexcept { return static_cast<std::uint32_t>(m_Members.size()) - m_Rejected; }
		std::uint32_t GetRejected() const noexcept { return m_Rejected; }

		// Where the units and the characters are after the latest step (PhysicsQueries).
		void FindNearest(std::span<const UnitSearch> searches, std::vector<UnitHit>& hits, JobSystem& workers);
		void FindInRange(std::span<const UnitSearch> searches, std::vector<UnitHit>& hits, std::vector<std::uint32_t>& starts,
			JobSystem& workers);

	private:
		struct Member
		{
			std::uint64_t Id = 0;
			ECS::Entity Entity;
		};

		// One unit or character for the grid.
		struct Body
		{
			float X = 0.0f;
			float Y = 0.0f;
			float VelocityX = 0.0f;
			float VelocityY = 0.0f;
			float Radius = 0.0f;
			// Its middle and half its whole height.
			float Z = 0.0f;
			float Half = 0.0f;
			// 0 for one that is not there: a rejected unit.
			std::uint32_t Layers = 0;
			std::int32_t CellX = 0;
			std::int32_t CellY = 0;
			// Units come first, in persistent-ID order, then characters.
			std::uint32_t Index = 0;
			std::uint32_t Bucket = 0;
			// Metres still to walk to its place: 0 once there, infinite without a goal or a way. Near its place, a unit makes
			// way for its own side's units with clearly further to walk (MindOthers), and walks back.
			float Remaining = std::numeric_limits<float>::infinity();
		};

		// Who is near whom: units sorted by the cell they are in, in persistent-ID order within one. Cells are found by
		// a hash, so one unit far away costs nothing.
		struct Near
		{
			std::vector<Body> Sorted;
			std::vector<std::uint32_t> Starts;
			// The layers of everything in a bucket, so a search skips buckets without what it looks for.
			std::vector<std::uint32_t> Layers;
			float CellSize = 1.0f;
			std::uint32_t Mask = 0;

			void Build(std::vector<Body>& bodies, float cellSize)
			{
				Reserve(bodies.size(), cellSize);
				Fill(bodies);
			}
			// Sizes the grid for `count` bodies, so that Fill, which may run on a worker, needs no memory of its own.
			void Reserve(std::size_t count, float cellSize);
			// Sorts the bodies into the grid and gives each its index, cell and bucket.
			void Fill(std::vector<Body>& bodies) noexcept;
			std::int32_t Cell(float value) const noexcept;
			std::uint32_t Bucket(std::int32_t x, std::int32_t y) const noexcept;
			// Calls visit(body) for each body of a cell whose layers are in `layers`.
			template<typename Function>
			void ForEach(std::int32_t x, std::int32_t y, std::uint32_t layers, Function&& visit) const;
		};

		// What a unit is about to do this step, read before any unit moves.
		struct Plan
		{
			std::uint32_t Mover = 0;
			std::uint32_t Transform = 0;
			// PoolView::NoIndex without one, or with one that is not active.
			std::uint32_t Goal = 0;
			std::uint32_t Cell = WalkGrid::NoCell;
			std::uint32_t Field = GroupPaths::NoField;
			bool Valid = false;
			bool Direct = false;
			// On its way without squeezing through its own side (MoverGoalComponent::KeepsApart).
			bool KeepsApart = false;
		};

		// One unit's step as Move works it out, one part after the other.
		struct Motion
		{
			// The velocity it wants.
			float WantX = 0.0f;
			float WantY = 0.0f;
			// How far the others push it, in metres.
			float PushX = 0.0f;
			float PushY = 0.0f;
			Vec3 Velocity{};
			// Where it ends up.
			float X = 0.0f;
			float Y = 0.0f;
			float Feet = 0.0f;
			std::uint32_t Cell = WalkGrid::NoCell;
			ECS::MoverGround Ground = ECS::MoverGround::InAir;
			Vec3 GroundNormal{};

			void LimitWish(float maxSpeed) noexcept;
			void Accelerate(bool stands, float seconds) noexcept;
		};

		void Read(const Pools& pools, const WalkGrid& grid, std::uint32_t unit) noexcept;
		void Report(Scene& scene, const Pools& pools);
		void ChooseFields(const Pools& pools, const WalkGrid& grid);
		void Move(const Pools& pools, const WalkGrid& grid, std::uint32_t unit, float seconds) noexcept;
		void SteerToGoal(const Pools& pools, const WalkGrid& grid, const Plan& plan, const Body& own, float maxSpeed,
			Motion& motion) const noexcept;
		void MindOthers(std::uint32_t unit, float maxSpeed, Motion& motion) const noexcept;
		static void Walk(const WalkGrid& grid, const Body& own, float seconds, Motion& motion) noexcept;
		static void Settle(const WalkGrid& grid, const Body& own, bool onGround, float gravityScale, float seconds, Motion& motion) noexcept;
		void BuildQueries();
		// Waits for the search grid a worker builds after a step, before anything reads or changes m_After.
		void JoinQueries() noexcept;

		// In persistent-ID order.
		std::vector<Member> m_Members;
		// By entity index: whether it is in m_Members.
		std::vector<std::uint8_t> m_IsMember;
		std::vector<Member> m_Added;
		std::vector<Plan> m_Plans;
		// Everyone's place before the step, and after it.
		std::vector<Body> m_Before;
		std::vector<Body> m_After;
		std::vector<ECS::Entity> m_ObstacleEntities;
		Near m_Near;
		Near m_Queries;
		bool m_QueriesBuilt = false;
		// Whether a search came since the last step.
		bool m_Searched = false;
		// 1 while a worker builds m_Queries from m_After, on m_QueryWorkers.
		std::atomic<std::uint32_t> m_QueriesPending{ 0 };
		JobSystem* m_QueryWorkers = nullptr;
		float m_CellSize = 0.0f;
		GroupPaths m_Paths;
		// This step's goal places and their fields.
		struct GoalField
		{
			Vec3 Goal{};
			std::uint32_t Field = GroupPaths::NoField;
		};
		std::vector<GoalField> m_Goals;
		std::uint32_t m_Rejected = 0;
		std::uint32_t m_Step = 0;
		// Units left out, so each is reported once.
		std::unordered_map<std::uint64_t, std::string> m_Problems;
		// Reused by FindInRange, one per chunk of searches.
		std::vector<std::vector<UnitHit>> m_ChunkHits;
	};
}
