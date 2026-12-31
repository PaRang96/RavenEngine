#include "Physics/WalkGrid.hpp"

#include "Core/JobSystem.hpp"
#include "Physics/JoltSupport.hpp"
#include "Raven/Core/Log.hpp"

#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace Raven::Physics
{
	namespace
	{
		// Only bodies that never move: the ground and what stands on it.
		class StaticOnly final : public JPH::ObjectLayerFilter
		{
		public:
			bool ShouldCollide(JPH::ObjectLayer layer) const override { return (layer & MovingBit) == 0; }
		};

		// Casts start this far above everything and end this far below it.
		constexpr float CastMargin = 1.0f;
		// Half the height of the flat box that feels for obstacles beside a cell's middle.
		constexpr float FeelerHalfHeight = 0.05f;
	}

	void WalkGrid::Bounds::Add(Vec3 low, Vec3 high) noexcept
	{
		if (!Any)
		{
			Low = low;
			High = high;
			Any = true;
			return;
		}
		Low = { std::min(Low.X, low.X), std::min(Low.Y, low.Y), std::min(Low.Z, low.Z) };
		High = { std::max(High.X, high.X), std::max(High.Y, high.Y), std::max(High.Z, high.Z) };
	}

	void WalkGrid::Touch(Vec3 low, Vec3 high) noexcept
	{
		m_Touched.Add(low, high);
	}

	void WalkGrid::Clear() noexcept
	{
		m_Cells.clear();
		m_Regions.clear();
		m_Width = m_Height = 0;
		m_All = {};
		m_Touched = {};
	}

	bool WalkGrid::Update(const JPH::PhysicsSystem& system, JobSystem& workers)
	{
		if (!m_Touched.Any)
			return false;
		m_All.Add(m_Touched.Low, m_Touched.High);
		// Snapped to whole coarse cells, so the grid starts at the same place whatever order the colliders came in.
		constexpr float Snap = 16.0f;
		const auto down = [](float value) { return std::floor(value / Snap) * Snap; };
		const auto up = [](float value) { return std::ceil(value / Snap) * Snap; };
		const float minX = down(m_All.Low.X), minY = down(m_All.Low.Y);
		const double sizeX = std::max(Snap, up(m_All.High.X) - minX), sizeY = std::max(Snap, up(m_All.High.Y) - minY);
		float cellSize = FinestCell;
		while (sizeX * sizeY / (static_cast<double>(cellSize) * cellSize) > static_cast<double>(MaxCells))
			cellSize *= 2.0f;
		const auto width = static_cast<std::uint32_t>(std::ceil(sizeX / cellSize));
		const auto height = static_cast<std::uint32_t>(std::ceil(sizeY / cellSize));
		const bool whole = m_Cells.empty() || minX != m_MinX || minY != m_MinY || cellSize != m_CellSize || width != m_Width ||
			height != m_Height;
		if (whole)
		{
			if (cellSize != FinestCell && cellSize != m_CellSize)
				Log(LogLevel::Info, std::format("The static colliders cover {:.0f} x {:.0f} m, so crowd units find their way on "
					"cells of {} m in place of {}", sizeX, sizeY, cellSize, FinestCell));
			m_Cells.assign(std::size_t{ width } * height, Cell{});
			m_MinX = minX;
			m_MinY = minY;
			m_CellSize = cellSize;
			m_PerMetre = 1.0f / cellSize;
			m_Width = width;
			m_Height = height;
		}
		// The touched cells, and one more on each side, whose edges they share.
		const auto indexOf = [&](float metres, std::uint32_t count)
		{
			return std::clamp(static_cast<int>(std::floor(metres * m_PerMetre)), 0, static_cast<int>(count) - 1);
		};
		const auto column = [&](float x) { return indexOf(x - m_MinX, m_Width); };
		const auto row = [&](float y) { return indexOf(y - m_MinY, m_Height); };
		const int x0 = whole ? 0 : std::max(0, column(m_Touched.Low.X) - 1);
		const int x1 = whole ? static_cast<int>(m_Width) - 1 : std::min(static_cast<int>(m_Width) - 1, column(m_Touched.High.X) + 1);
		const int y0 = whole ? 0 : std::max(0, row(m_Touched.Low.Y) - 1);
		const int y1 = whole ? static_cast<int>(m_Height) - 1 : std::min(static_cast<int>(m_Height) - 1, row(m_Touched.High.Y) + 1);
		m_Touched = {};

		const auto& query = system.GetNarrowPhaseQueryNoLock();
		const auto& locks = system.GetBodyLockInterfaceNoLock();
		const float top = m_All.High.Z + CastMargin;
		const float distance = top - (m_All.Low.Z - CastMargin);
		const float half = 0.5f * m_CellSize;
		const StaticOnly statics;
		// Embedded: the box lives on this stack frame and no cast keeps it.
		JPH::BoxShape feeler(JPH::Vec3(half, half, FeelerHalfHeight), 0.0f);
		feeler.SetEmbedded();
		const float steepest = std::cos(MaxSlope);
		workers.ParallelFor(static_cast<std::uint32_t>(y1 - y0 + 1), [&](std::uint32_t line) noexcept
		{
			const auto y = static_cast<std::uint32_t>(y0) + line;
			for (auto x = static_cast<std::uint32_t>(x0); x <= static_cast<std::uint32_t>(x1); ++x)
			{
				const auto index = y * m_Width + x;
				Cell cell;
				const JPH::RVec3 from(MiddleX(index), MiddleY(index), top);
				const JPH::RRayCast ray{ from, JPH::Vec3(0.0f, 0.0f, -distance) };
				JPH::RayCastResult hit;
				if (query.CastRay(ray, hit, {}, statics))
				{
					JPH::BodyLockRead lock(locks, hit.mBodyID);
					const auto point = ray.GetPointOnRay(hit.mFraction);
					const auto normal = lock.Succeeded() ? lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point) :
						JPH::Vec3::sAxisZ();
					cell.Height = static_cast<float>(point.GetZ());
					if (normal.GetZ() >= steepest)
					{
						cell.RiseX = -normal.GetX() / normal.GetZ();
						cell.RiseY = -normal.GetY() / normal.GetZ();
						// Something in the cell but beside its middle, such as a thin wall, that is too high to step on.
						const auto cast = JPH::RShapeCast::sFromWorldTransform(&feeler, JPH::Vec3::sOne(),
							JPH::RMat44::sTranslation(from), JPH::Vec3(0.0f, 0.0f, -distance));
						JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> first;
						query.CastShape(cast, {}, JPH::RVec3::sZero(), first, {}, statics);
						const float highest = first.HadHit() ? top - first.mHit.mFraction * distance - FeelerHalfHeight : cell.Height;
						const float slope = (std::abs(cell.RiseX) + std::abs(cell.RiseY)) * half;
						if (highest <= cell.Height + slope + MaxStep)
							cell.Flags = Walkable;
					}
				}
				m_Cells[index] = cell;
			}
		});
		// Which steps from cell to cell a unit can take: the two grounds meet within a step at their shared edge.
		const auto meets = [&](const Cell& a, const Cell& b, float Cell::* rise)
		{
			return (a.Flags & b.Flags & Walkable) != 0 &&
				std::abs((a.Height + a.*rise * half) - (b.Height - b.*rise * half)) <= MaxStep;
		};
		const int edgeX0 = std::max(0, x0 - 1), edgeY0 = std::max(0, y0 - 1);
		for (int y = edgeY0; y <= y1; ++y)
			for (int x = edgeX0; x <= x1; ++x)
			{
				const auto index = static_cast<std::uint32_t>(y) * m_Width + static_cast<std::uint32_t>(x);
				auto& cell = m_Cells[index];
				cell.Flags &= Walkable;
				if (x + 1 < static_cast<int>(m_Width) && meets(cell, m_Cells[index + 1], &Cell::RiseX))
					cell.Flags |= PassX;
				if (y + 1 < static_cast<int>(m_Height) && meets(cell, m_Cells[index + m_Width], &Cell::RiseY))
					cell.Flags |= PassY;
			}
		for (int y = edgeY0; y <= std::min(static_cast<int>(m_Height) - 1, y1 + 1); ++y)
			for (int x = edgeX0; x <= std::min(static_cast<int>(m_Width) - 1, x1 + 1); ++x)
			{
				const auto index = static_cast<std::uint32_t>(y) * m_Width + static_cast<std::uint32_t>(x);
				auto& cell = m_Cells[index];
				const bool open = (cell.Flags & PassX) && (cell.Flags & PassY) && x > 0 && y > 0 &&
					(m_Cells[index - 1].Flags & PassX) && (m_Cells[index - m_Width].Flags & PassY);
				cell.Flags = open ? cell.Flags & ~NearEdge : cell.Flags | NearEdge;
			}
		FindRegions();
		return true;
	}

	void WalkGrid::FindRegions()
	{
		m_Regions.assign(m_Cells.size(), NoCell);
		const auto join = [&](std::uint32_t cell, std::uint32_t region)
		{
			if (m_Regions[cell] == NoCell)
			{
				m_Regions[cell] = region;
				m_Flood.push_back(cell);
			}
		};
		for (std::uint32_t first = 0; first < m_Cells.size(); ++first)
		{
			if (!(m_Cells[first].Flags & Walkable) || m_Regions[first] != NoCell)
				continue;
			join(first, first);
			while (!m_Flood.empty())
			{
				const auto cell = m_Flood.back();
				m_Flood.pop_back();
				const auto column = cell % m_Width;
				// A step joins two cells both ways: PassX and PassY are kept on the cell at its left and below.
				if (m_Cells[cell].Flags & PassX)
					join(cell + 1, first);
				if (m_Cells[cell].Flags & PassY)
					join(cell + m_Width, first);
				if (column > 0 && (m_Cells[cell - 1].Flags & PassX))
					join(cell - 1, first);
				if (cell >= m_Width && (m_Cells[cell - m_Width].Flags & PassY))
					join(cell - m_Width, first);
			}
		}
	}

	std::uint32_t WalkGrid::NearestWalkable(float x, float y, float reach, float highest) const noexcept
	{
		if (m_Cells.empty() || !std::isfinite(x) || !std::isfinite(y))
			return NoCell;
		if (const auto cell = CellAt(x, y); cell != NoCell && (m_Cells[cell].Flags & Walkable) && m_Cells[cell].Height <= highest)
			return cell;
		// Far outside the grid the conversion below would overflow, and nothing is in reach.
		const float column = (x - m_MinX) * m_PerMetre, row = (y - m_MinY) * m_PerMetre, cells = reach * m_PerMetre;
		if (column < -cells || row < -cells || column > static_cast<float>(m_Width) + cells ||
			row > static_cast<float>(m_Height) + cells)
			return NoCell;
		const int middleX = static_cast<int>(std::floor(column)), middleY = static_cast<int>(std::floor(row));
		const int rings = static_cast<int>(std::ceil(cells));
		std::uint32_t found = NoCell;
		float best = reach * reach;
		for (int ring = 0; ring <= rings; ++ring)
		{
			// Every cell of this ring is at least this far away.
			const float nearest = (static_cast<float>(ring) - 1.0f) * m_CellSize;
			if (nearest > 0.0f && nearest * nearest > best)
				break;
			for (int dy = -ring; dy <= ring; ++dy)
				for (int dx = -ring; dx <= ring; dx += std::abs(dy) == ring || dx == ring ? 1 : 2 * ring)
				{
					const int cx = middleX + dx, cy = middleY + dy;
					if (cx < 0 || cy < 0 || cx >= static_cast<int>(m_Width) || cy >= static_cast<int>(m_Height))
						continue;
					const auto cell = static_cast<std::uint32_t>(cy) * m_Width + static_cast<std::uint32_t>(cx);
					if (!(m_Cells[cell].Flags & Walkable) || m_Cells[cell].Height > highest)
						continue;
					const float ax = MiddleX(cell) - x, ay = MiddleY(cell) - y;
					if (const float away = ax * ax + ay * ay; away < best)
					{
						best = away;
						found = cell;
					}
				}
		}
		return found;
	}

	float WalkGrid::HeightIn(std::uint32_t cell, float x, float y) const noexcept
	{
		const auto& own = m_Cells[cell];
		const float dx = x - MiddleX(cell), dy = y - MiddleY(cell);
		const auto cx = static_cast<int>(cell % m_Width), cy = static_cast<int>(cell / m_Width);
		const int sx = dx < 0.0f ? -1 : 1, sy = dy < 0.0f ? -1 : 1;
		// A neighbour's middle, or what this cell's own slope says there when a unit cannot step to it.
		const auto height = [&](int stepX, int stepY)
		{
			const int nx = cx + stepX, ny = cy + stepY;
			const float rise = (own.RiseX * static_cast<float>(stepX) + own.RiseY * static_cast<float>(stepY)) * m_CellSize;
			if (nx < 0 || ny < 0 || nx >= static_cast<int>(m_Width) || ny >= static_cast<int>(m_Height))
				return own.Height + rise;
			const auto other = static_cast<std::uint32_t>(ny) * m_Width + static_cast<std::uint32_t>(nx);
			return Blocks(cell, other, 1) ? own.Height + rise : m_Cells[other].Height;
		};
		const float fx = std::abs(dx) * m_PerMetre, fy = std::abs(dy) * m_PerMetre;
		const float near = own.Height * (1.0f - fx) + height(sx, 0) * fx;
		const float far = height(0, sy) * (1.0f - fx) + height(sx, sy) * fx;
		return near * (1.0f - fy) + far * fy;
	}

	std::optional<float> WalkGrid::HeightAt(float x, float y) const noexcept
	{
		const auto cell = CellAt(x, y);
		if (cell == NoCell || !(m_Cells[cell].Flags & Walkable))
			return std::nullopt;
		return HeightIn(cell, x, y);
	}

	std::optional<std::uint32_t> WalkGrid::RegionAt(float x, float y) const noexcept
	{
		const auto cell = CellAt(x, y);
		if (cell == NoCell || m_Regions[cell] == NoCell)
			return std::nullopt;
		return m_Regions[cell];
	}

	bool WalkGrid::Blocks(std::uint32_t from, std::uint32_t to, std::uint32_t steps) const noexcept
	{
		const auto& a = m_Cells[from];
		const auto& b = m_Cells[to];
		if (!(b.Flags & Walkable))
			return true;
		const float expected = a.Height + a.RiseX * (MiddleX(to) - MiddleX(from)) + a.RiseY * (MiddleY(to) - MiddleY(from));
		return std::abs(b.Height - expected) > MaxStep * static_cast<float>(steps);
	}

	bool WalkGrid::CanStep(std::uint32_t from, std::uint32_t to) const noexcept
	{
		return from == to || !Blocks(from, to, 1);
	}

	bool WalkGrid::IsOpen(std::uint32_t cell, float fromX, float fromY, float toX, float toY) const noexcept
	{
		const auto last = CellAt(toX, toY);
		if (last == NoCell)
			return false;
		const float dx = toX - fromX, dy = toY - fromY;
		const int stepX = dx < 0.0f ? -1 : 1, stepY = dy < 0.0f ? -1 : 1;
		// The share of the way at which the line enters the next column and the next row, and from one to the next.
		constexpr float Never = std::numeric_limits<float>::infinity();
		const float acrossX = dx != 0.0f ? m_CellSize / std::abs(dx) : Never, acrossY = dy != 0.0f ? m_CellSize / std::abs(dy) : Never;
		const float half = 0.5f * m_CellSize;
		float nextX = dx != 0.0f ? (MiddleX(cell) + static_cast<float>(stepX) * half - fromX) / dx : Never;
		float nextY = dy != 0.0f ? (MiddleY(cell) + static_cast<float>(stepY) * half - fromY) / dy : Never;
		for (std::uint32_t steps = m_Width + m_Height; cell != last; --steps)
		{
			// Rounding led past the last cell.
			if (steps == 0 || std::min(nextX, nextY) > 1.0f)
				return true;
			const bool sideways = nextX < nextY;
			const auto beside = sideways ? static_cast<std::uint32_t>(static_cast<int>(cell) + stepX) :
				static_cast<std::uint32_t>(static_cast<int>(cell) + stepY * static_cast<int>(m_Width));
			const auto lower = std::min(cell, beside);
			if (lower >= m_Cells.size() || !(m_Cells[lower].Flags & (sideways ? PassX : PassY)))
				return false;
			(sideways ? nextX : nextY) += sideways ? acrossX : acrossY;
			cell = beside;
		}
		return true;
	}

	void WalkGrid::KeepOut(std::uint32_t cell, float radius, float& x, float& y) const noexcept
	{
		const int reach = std::max(1, static_cast<int>(std::ceil(radius * m_PerMetre)));
		const auto cx = static_cast<int>(cell % m_Width), cy = static_cast<int>(cell / m_Width);
		// In the open, the usual case: nothing to test.
		if (reach == 1 && !(m_Cells[cell].Flags & NearEdge))
			return;
		const float half = 0.5f * m_CellSize;
		// Sides before corners, so a unit slides along a wall made of several cells without catching on them.
		for (const bool corners : { false, true })
			for (int dy = -reach; dy <= reach; ++dy)
				for (int dx = -reach; dx <= reach; ++dx)
				{
					if ((dx == 0 && dy == 0) || (dx != 0 && dy != 0) != corners)
						continue;
					const int nx = cx + dx, ny = cy + dy;
					const bool inside = nx >= 0 && ny >= 0 && nx < static_cast<int>(m_Width) && ny < static_cast<int>(m_Height);
					const auto steps = static_cast<std::uint32_t>(std::max(std::abs(dx), std::abs(dy)));
					if (inside && !Blocks(cell, static_cast<std::uint32_t>(ny) * m_Width + static_cast<std::uint32_t>(nx), steps))
						continue;
					const float middleX = m_MinX + (static_cast<float>(nx) + 0.5f) * m_CellSize;
					const float middleY = m_MinY + (static_cast<float>(ny) + 0.5f) * m_CellSize;
					const float awayX = x - std::clamp(x, middleX - half, middleX + half);
					const float awayY = y - std::clamp(y, middleY - half, middleY + half);
					const float squared = awayX * awayX + awayY * awayY;
					if (squared >= radius * radius)
						continue;
					if (squared > 0.0f)
					{
						const float length = std::sqrt(squared);
						const float push = (radius - length) / length;
						x += awayX * push;
						y += awayY * push;
					}
					// Already inside it: back toward the cell the unit came from.
					else if (dx != 0)
						x = middleX - static_cast<float>(dx > 0 ? 1 : -1) * (half + radius);
					else
						y = middleY - static_cast<float>(dy > 0 ? 1 : -1) * (half + radius);
				}
	}
}
