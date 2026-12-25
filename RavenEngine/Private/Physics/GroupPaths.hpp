#pragma once

#include "Physics/WalkGrid.hpp"

#include <atomic>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace Raven::Physics
{
	// The ways of whole groups (docs/CrowdsDesign.md, CR6). Units sent to one place share one field: how far every
	// cell is from there on foot. Each unit walks toward smaller distances, so 2,500 units cost one search. A field
	// grows outward from its goal by a fixed number of cells a step, never by the clock, so every run repeats, and
	// only as far as a unit needs it.
	class GroupPaths
	{
	public:
		GroupPaths() = default;
		~GroupPaths() { Finish(); }
		GroupPaths(const GroupPaths&) = delete;
		GroupPaths& operator=(const GroupPaths&) = delete;

		static constexpr std::uint32_t NoField = 0xffffffffu;
		// Different goals at once; units beyond them walk straight ahead. Fewer on very large grids (MaxFieldCells).
		static constexpr std::uint32_t MaxFields = 64;
		static constexpr std::size_t MaxFieldCells = std::size_t{ 1 } << 25;
		// Cells a field reaches in one step: 160,000 cells, 200 by 200 m, take a third of a second.
		static constexpr std::uint32_t CellsPerStep = 8192;
		// Steps a field is kept without a unit, so units that stop for a fight find it again.
		static constexpr std::uint32_t KeptSteps = 300;

		// Before a step's units ask. A grid that changed starts every field again.
		void Begin(const WalkGrid& grid, bool changed);
		// The field toward a walkable goal cell, made when new; NoField when there is no room.
		std::uint32_t Find(std::uint32_t goal);
		// A unit in `cell` follows the field this step, so it grows until it is there.
		void Follow(std::uint32_t field, std::uint32_t cell) noexcept;
		// Starts growing the followed fields on the workers, one thread each, for the next step: a step never waits
		// for its own. Until Finish returns, neither the grid nor anything here may be touched.
		void StartGrowing(const WalkGrid& grid, JobSystem& workers);
		void Finish() noexcept;
		void Clear() noexcept;

		// The way on from a place in `cell`, a unit vector. False where the field has not arrived or cannot.
		bool Direction(const WalkGrid& grid, std::uint32_t field, std::uint32_t cell, float x, float y, float& outX,
			float& outY) const noexcept;
		// Metres on foot from a cell to the goal; infinity where the field has not arrived or cannot.
		float Distance(std::uint32_t field, std::uint32_t cell) const noexcept { return m_Fields[field].Distances[cell]; }
		// The field has reached everything it can.
		bool IsComplete(std::uint32_t field) const noexcept { return m_Fields[field].Front.empty(); }

	private:
		static constexpr float Far = std::numeric_limits<float>::infinity();
		struct Field
		{
			std::uint32_t Goal = WalkGrid::NoCell;
			std::uint64_t LastUsed = 0;
			bool Wanted = false;
			std::vector<float> Distances;
			std::vector<std::uint8_t> Settled;
			// Cells next to the settled ones, nearest first; the cell index breaks ties, so every run repeats.
			std::vector<std::pair<float, std::uint32_t>> Front;
		};

		void Grow(std::uint32_t growing) noexcept;
		static void Start(const WalkGrid& grid, Field& field);
		static bool CellDirection(const WalkGrid& grid, const Field& field, std::uint32_t cell, float& outX, float& outY) noexcept;

		std::vector<Field> m_Fields;
		std::vector<std::uint32_t> m_Growing;
		const WalkGrid* m_Grid = nullptr;
		// The workers still growing fields.
		JobSystem* m_Workers = nullptr;
		std::atomic<std::uint32_t> m_Unfinished = 0;
		std::uint64_t m_Step = 0;
		bool m_ReportedFull = false;
	};
}
