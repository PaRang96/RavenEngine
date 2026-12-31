#pragma once

#include "Raven/Math/Transform.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace JPH
{
	class PhysicsSystem;
}

namespace Raven
{
	class JobSystem;
}

namespace Raven::Physics
{
	// Where crowd units can walk, and how high the ground is there (docs/CrowdsDesign.md, CR6): a grid over the
	// static colliders, read from Jolt from above. It holds one height per place, the highest, so a unit cannot walk
	// under a roof or a bridge. Only the cells below a changed collider are read again.
	class WalkGrid
	{
	public:
		// Cells are this wide, or a power of two wider where the static colliders cover more than MaxCells.
		static constexpr float FinestCell = 0.5f;
		static constexpr std::size_t MaxCells = std::size_t{ 1 } << 22;
		// The highest edge a unit steps over, as the character backend's.
		static constexpr float MaxStep = 0.4f;
		// The steepest ground a unit walks on, in radians: MoverComponent's default.
		static constexpr float MaxSlope = 0.87f;
		static constexpr std::uint32_t NoCell = 0xffffffffu;

		struct Cell
		{
			// At the cell's middle, with how fast it rises along X and Y.
			float Height = 0.0f;
			float RiseX = 0.0f;
			float RiseY = 0.0f;
			std::uint32_t Flags = 0;
		};
		// A unit can stand here.
		static constexpr std::uint32_t Walkable = 1;
		// A unit can step from here to the next cell along +X and along +Y.
		static constexpr std::uint32_t PassX = 2;
		static constexpr std::uint32_t PassY = 4;
		// Next to a place no unit can go to.
		static constexpr std::uint32_t NearEdge = 8;

		// A static collider within these bounds was added, changed or removed.
		void Touch(Vec3 low, Vec3 high) noexcept;
		void Clear() noexcept;
		// Reads the touched places again. True when a cell changed.
		bool Update(const JPH::PhysicsSystem& system, JobSystem& workers);

		bool IsEmpty() const noexcept { return m_Cells.empty(); }
		float GetCellSize() const noexcept { return m_CellSize; }
		std::uint32_t GetWidth() const noexcept { return m_Width; }
		std::uint32_t GetHeight() const noexcept { return m_Height; }
		std::size_t GetCellCount() const noexcept { return m_Cells.size(); }
		const Cell& At(std::uint32_t cell) const noexcept { return m_Cells[cell]; }

		// The cell under a place, or NoCell outside the grid.
		std::uint32_t CellAt(float x, float y) const noexcept
		{
			const float column = (x - m_MinX) * m_PerMetre;
			const float row = (y - m_MinY) * m_PerMetre;
			// A NaN fails these too.
			if (!(column >= 0.0f && row >= 0.0f && column < static_cast<float>(m_Width) && row < static_cast<float>(m_Height)))
				return NoCell;
			return static_cast<std::uint32_t>(row) * m_Width + static_cast<std::uint32_t>(column);
		}
		float MiddleX(std::uint32_t cell) const noexcept { return m_MinX + (static_cast<float>(cell % m_Width) + 0.5f) * m_CellSize; }
		float MiddleY(std::uint32_t cell) const noexcept { return m_MinY + (static_cast<float>(cell / m_Width) + 0.5f) * m_CellSize; }
		// The walkable cell nearest to a place within `reach` metres and no higher than `highest`, or NoCell.
		std::uint32_t NearestWalkable(float x, float y, float reach, float highest = std::numeric_limits<float>::infinity()) const noexcept;
		// The ground's height at a place in `cell`, smooth over the cells a unit can step to.
		float HeightIn(std::uint32_t cell, float x, float y) const noexcept;
		// The height of walkable ground at a place; empty where no unit can stand.
		std::optional<float> HeightAt(float x, float y) const noexcept;
		// The patch of ground under a place: units walk between the cells of one patch, step by step, and never onto
		// another, such as a rock's top. Named by its first cell; empty where no unit can stand.
		std::optional<std::uint32_t> RegionAt(float x, float y) const noexcept;
		// Whether a unit can step from a cell to one beside it, corners included, or stay in it.
		bool CanStep(std::uint32_t from, std::uint32_t to) const noexcept;
		// Whether the straight way from a place in walkable `cell` to another is free of what a unit cannot walk over.
		bool IsOpen(std::uint32_t cell, float fromX, float fromY, float toX, float toY) const noexcept;
		// Moves a circle of `radius` at a place in walkable `cell` out of what a unit in that cell cannot walk to.
		void KeepOut(std::uint32_t cell, float radius, float& x, float& y) const noexcept;

	private:
		// Whether a unit standing in `from` could not be in `to`, `steps` cells away.
		bool Blocks(std::uint32_t from, std::uint32_t to, std::uint32_t steps) const noexcept;
		// Joins the walkable cells into patches again, over the whole grid, after cells changed.
		void FindRegions();

		std::vector<Cell> m_Cells;
		// Each cell's patch (RegionAt), NoCell where no unit can stand; and the cells still to join, kept between floods.
		std::vector<std::uint32_t> m_Regions;
		std::vector<std::uint32_t> m_Flood;
		float m_MinX = 0.0f;
		float m_MinY = 0.0f;
		float m_CellSize = FinestCell;
		float m_PerMetre = 1.0f / FinestCell;
		std::uint32_t m_Width = 0;
		std::uint32_t m_Height = 0;
		// The bounds of every static collider seen so far, and of those touched since the last Update.
		struct Bounds
		{
			Vec3 Low{};
			Vec3 High{};
			bool Any = false;
			void Add(Vec3 low, Vec3 high) noexcept;
		};
		Bounds m_All;
		Bounds m_Touched;
	};
}
