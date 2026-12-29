#pragma once

#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <span>
#include <stdexcept>
#include <vector>

namespace Raven
{
	// Gives each of a group's members one of the group's new places so that their paths seldom cross, as soldiers of a
	// formation do when it turns, widens or moves (docs/CrowdsDesign.md, section 19). Both are cut into rows of `wide`
	// along `forward`, the front row first, and matched row by row from one side to the other: the man in front stays
	// in front, the man on the left stays on the left. The height does not matter. `placeOf[member]` is the index in
	// `places` it gets; `places` and `members` are as many. Ties go by index, so the result is the same on every run.
	inline void MatchPlaces(std::span<const Vec3> members, std::span<const Vec3> places, Vec3 forward, std::uint32_t wide,
		std::span<std::uint32_t> placeOf)
	{
		if (members.size() != places.size() || placeOf.size() != members.size())
			throw std::invalid_argument("MatchPlaces needs as many members, places and results");
		wide = std::max<std::uint32_t>(wide, 1);
		// The side is forward turned a quarter to the left.
		const auto ahead = [&](Vec3 point) { return point.X * forward.X + point.Y * forward.Y; };
		const auto across = [&](Vec3 point) { return point.Y * forward.X - point.X * forward.Y; };
		const auto order = [&](std::span<const Vec3> points)
		{
			std::vector<std::uint32_t> sorted(points.size());
			std::iota(sorted.begin(), sorted.end(), 0u);
			std::ranges::sort(sorted, [&](std::uint32_t left, std::uint32_t right)
			{
				const float a = ahead(points[left]), b = ahead(points[right]);
				return a != b ? a > b : left < right;
			});
			for (std::size_t first = 0; first < sorted.size(); first += wide)
			{
				const auto row = sorted.begin() + static_cast<std::ptrdiff_t>(first);
				const auto end = sorted.begin() + static_cast<std::ptrdiff_t>(std::min(first + wide, sorted.size()));
				std::sort(row, end, [&](std::uint32_t left, std::uint32_t right)
				{
					const float a = across(points[left]), b = across(points[right]);
					return a != b ? a < b : left < right;
				});
			}
			return sorted;
		};
		const auto from = order(members);
		const auto to = order(places);
		for (std::size_t index = 0; index < from.size(); ++index)
			placeOf[from[index]] = to[index];
	}
}
