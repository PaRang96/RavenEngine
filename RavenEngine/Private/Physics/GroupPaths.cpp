#include "Physics/GroupPaths.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <thread>

namespace Raven::Physics
{
	namespace
	{
		// Walking beside a wall counts this many times its length, so groups keep off it where there is room.
		constexpr float EdgeCost = 2.0f;

		// Calls visit(neighbour, sideways) for each cell a unit can step to from `cell`.
		template<typename Function>
		void ForEachStep(const WalkGrid& grid, std::uint32_t cell, Function&& visit)
		{
			const auto width = grid.GetWidth();
			const auto flags = grid.At(cell).Flags;
			if (flags & WalkGrid::PassX)
				visit(cell + 1, true);
			if (flags & WalkGrid::PassY)
				visit(cell + width, false);
			if (cell % width != 0 && (grid.At(cell - 1).Flags & WalkGrid::PassX))
				visit(cell - 1, true);
			if (cell >= width && (grid.At(cell - width).Flags & WalkGrid::PassY))
				visit(cell - width, false);
		}
	}

	void GroupPaths::StartGrowing(const WalkGrid& grid, JobSystem& workers)
	{
		m_Grid = &grid;
		m_Workers = &workers;
		for (std::uint32_t index = 0; index < m_Growing.size(); ++index)
		{
			m_Unfinished.fetch_add(1, std::memory_order_relaxed);
			try
			{
				workers.Submit([](void* paths, std::uint32_t growing) noexcept
				{
					auto& self = *static_cast<GroupPaths*>(paths);
					self.Grow(growing);
					// Finish's last look at this object is the count, so nothing here may follow it.
					self.m_Unfinished.fetch_sub(1, std::memory_order_acq_rel);
				}, this, index);
			}
			catch (...)
			{
				// The queue could not grow: this field grows on another step.
				m_Unfinished.fetch_sub(1, std::memory_order_relaxed);
				throw;
			}
		}
	}

	void GroupPaths::Finish() noexcept
	{
		if (!m_Workers)
			return;
		// Usually long done: they ran while the frame went on. Queued ones run here.
		while (m_Unfinished.load(std::memory_order_acquire) != 0)
			if (!m_Workers->RunOne())
				std::this_thread::yield();
		m_Workers = nullptr;
	}

	void GroupPaths::Clear() noexcept
	{
		Finish();
		m_Fields.clear();
		m_Growing.clear();
		m_Step = 0;
		m_ReportedFull = false;
	}

	void GroupPaths::Start(const WalkGrid& grid, Field& field)
	{
		field.Distances.assign(grid.GetCellCount(), Far);
		field.Settled.assign(grid.GetCellCount(), 0);
		field.Front.clear();
		field.Distances[field.Goal] = 0.0f;
		field.Front.emplace_back(0.0f, field.Goal);
	}

	void GroupPaths::Begin(const WalkGrid& grid, bool changed)
	{
		++m_Step;
		m_Grid = &grid;
		m_Growing.clear();
		for (auto& field : m_Fields)
		{
			field.Wanted = false;
			if (field.Goal == WalkGrid::NoCell)
				continue;
			// A changed grid may have other cells altogether; units ask again for the goals that still matter.
			if (changed || m_Step - field.LastUsed > KeptSteps)
				field.Goal = WalkGrid::NoCell;
		}
	}

	std::uint32_t GroupPaths::Find(std::uint32_t goal)
	{
		std::uint32_t free = NoField;
		for (std::uint32_t index = 0; index < m_Fields.size(); ++index)
		{
			if (m_Fields[index].Goal == goal)
				return index;
			if (free == NoField && m_Fields[index].Goal == WalkGrid::NoCell)
				free = index;
		}
		const auto room = std::clamp<std::size_t>(MaxFieldCells / std::max<std::size_t>(m_Grid->GetCellCount(), 1), 4, MaxFields);
		if (free == NoField)
		{
			if (m_Fields.size() >= room)
			{
				if (!m_ReportedFull)
					Log(LogLevel::Warning, "Crowd units have more different goals than there is room for paths; the units of "
						"further goals walk straight ahead. Give units of one group the same Goal and their own Offset");
				m_ReportedFull = true;
				return NoField;
			}
			free = static_cast<std::uint32_t>(m_Fields.size());
			m_Fields.emplace_back();
		}
		auto& field = m_Fields[free];
		field.Goal = goal;
		field.LastUsed = m_Step;
		Start(*m_Grid, field);
		return free;
	}

	void GroupPaths::Follow(std::uint32_t index, std::uint32_t cell) noexcept
	{
		auto& field = m_Fields[index];
		field.LastUsed = m_Step;
		if (field.Wanted || field.Front.empty() || field.Settled[cell])
			return;
		field.Wanted = true;
		// Never more entries than fields, whose number is small; a failed allocation only delays this field.
		try
		{
			m_Growing.push_back(index);
		}
		catch (...)
		{
			field.Wanted = false;
		}
	}

	// Fast marching: each settled cell gives its neighbours the distance a straight front would have there, so ways
	// run in any direction and not only along the grid's.
	void GroupPaths::Grow(std::uint32_t growing) noexcept
	{
		const auto& grid = *m_Grid;
		auto& field = m_Fields[m_Growing[growing]];
		auto& front = field.Front;
		const auto later = std::greater<>{};
		for (std::uint32_t settled = 0; settled < CellsPerStep && !front.empty();)
		{
			std::pop_heap(front.begin(), front.end(), later);
			const auto cell = front.back().second;
			front.pop_back();
			// Reached again on a shorter way before.
			if (field.Settled[cell])
				continue;
			field.Settled[cell] = 1;
			++settled;
			ForEachStep(grid, cell, [&](std::uint32_t next, bool)
			{
				if (field.Settled[next])
					return;
				float besideX = Far, besideY = Far;
				ForEachStep(grid, next, [&](std::uint32_t from, bool sideways)
				{
					if (field.Settled[from])
						(sideways ? besideX : besideY) = std::min(sideways ? besideX : besideY, field.Distances[from]);
				});
				const float length = grid.GetCellSize() * ((grid.At(next).Flags & WalkGrid::NearEdge) ? EdgeCost : 1.0f);
				const float low = std::min(besideX, besideY), high = std::max(besideX, besideY);
				const float apart = high - low;
				const float distance = apart >= length ? low + length :
					0.5f * (low + high + std::sqrt(2.0f * length * length - apart * apart));
				if (distance < field.Distances[next])
				{
					field.Distances[next] = distance;
					front.emplace_back(distance, next);
					std::push_heap(front.begin(), front.end(), later);
				}
			});
		}
	}

	bool GroupPaths::CellDirection(const WalkGrid& grid, const Field& field, std::uint32_t cell, float& outX, float& outY) noexcept
	{
		const float here = field.Distances[cell];
		if (!field.Settled[cell])
			return false;
		float x = 0.0f, y = 0.0f;
		ForEachStep(grid, cell, [&](std::uint32_t next, bool sideways)
		{
			const float gain = field.Settled[next] ? here - field.Distances[next] : 0.0f;
			if (gain <= 0.0f)
				return;
			auto& axis = sideways ? x : y;
			if (gain > std::abs(axis))
				axis = next > cell ? gain : -gain;
		});
		const float length = std::sqrt(x * x + y * y);
		if (length <= 0.0f)
			return false;
		outX = x / length;
		outY = y / length;
		return true;
	}

	bool GroupPaths::Direction(const WalkGrid& grid, std::uint32_t index, std::uint32_t cell, float x, float y, float& outX,
		float& outY) const noexcept
	{
		const auto& field = m_Fields[index];
		float ownX = 0.0f, ownY = 0.0f;
		if (!CellDirection(grid, field, cell, ownX, ownY))
			return false;
		// Blended with the cells around the place, so a unit turns smoothly from cell to cell.
		const float dx = (x - grid.MiddleX(cell)) / grid.GetCellSize(), dy = (y - grid.MiddleY(cell)) / grid.GetCellSize();
		const auto width = grid.GetWidth();
		const std::uint32_t besideX = dx < 0.0f ? cell - 1 : cell + 1, besideY = dy < 0.0f ? cell - width : cell + width;
		const float fx = std::abs(dx), fy = std::abs(dy);
		float sumX = ownX * (1.0f - fx) * (1.0f - fy), sumY = ownY * (1.0f - fx) * (1.0f - fy);
		if (!(grid.At(cell).Flags & WalkGrid::NearEdge))
		{
			// Away from every edge all of these exist.
			const std::uint32_t corner = dy < 0.0f ? besideX - width : besideX + width;
			const std::pair<std::uint32_t, float> around[]{ { besideX, fx * (1.0f - fy) }, { besideY, (1.0f - fx) * fy },
				{ corner, fx * fy } };
			for (const auto& [other, weight] : around)
				if (float otherX = 0.0f, otherY = 0.0f; CellDirection(grid, field, other, otherX, otherY))
				{
					sumX += otherX * weight;
					sumY += otherY * weight;
				}
		}
		const float length = std::sqrt(sumX * sumX + sumY * sumY);
		// Opposite directions cancel on a ridge between two equal ways: the cell's own decides.
		outX = length > 1.0e-3f ? sumX / length : ownX;
		outY = length > 1.0e-3f ? sumY / length : ownY;
		return true;
	}
}
