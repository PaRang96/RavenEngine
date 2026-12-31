#include "Assets/VisibleSurface.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <numbers>

namespace Raven
{
	namespace
	{
		// The mesh is drawn as depths from this many directions, spread evenly over the sphere, into squares of this many
		// texels a side.
		constexpr std::uint32_t Directions = 32;
		constexpr std::uint32_t Resolution = 256;
		// A triangle turned further away than this (the cosine to the direction) is judged from other directions: its depth
		// changes too much within a texel.
		constexpr float LeastFacing = 0.5f;
		// Depths closer than this share of the mesh's size are the same surface.
		constexpr float SameSurface = 0.0005f;
		// Where a triangle is looked at, as shares of its corners: its middle, and near each corner.
		constexpr std::array<Vec3, 4> Samples{ { { 1.0f / 3, 1.0f / 3, 1.0f / 3 }, { 0.8f, 0.1f, 0.1f }, { 0.1f, 0.8f, 0.1f },
			{ 0.1f, 0.1f, 0.8f } } };

		float Length(Vec3 value) noexcept
		{
			return std::sqrt(Dot(value, value));
		}

		// One corner seen from a direction: X and Y in texels, Z larger the nearer it is, in texels too.
		using Projected = Vec3;

		struct DepthView
		{
			std::vector<float> Depths;

			float& At(std::uint32_t x, std::uint32_t y) noexcept { return Depths[std::size_t{ y } * Resolution + x]; }

			// The nearest depth at each texel center the triangle covers. `area` is twice its area, positive.
			void Draw(const Projected& a, const Projected& b, const Projected& c, float area) noexcept
			{
				const auto first = [](float low) { return static_cast<std::uint32_t>(std::max(std::ceil(low - 0.5f), 0.0f)); };
				const auto last = [](float high)
				{
					return static_cast<std::uint32_t>(std::clamp(std::floor(high - 0.5f) + 1.0f, 0.0f, static_cast<float>(Resolution)));
				};
				const auto right = last(std::max({ a.X, b.X, c.X }));
				const auto bottom = last(std::max({ a.Y, b.Y, c.Y }));
				for (auto y = first(std::min({ a.Y, b.Y, c.Y })); y < bottom; ++y)
					for (auto x = first(std::min({ a.X, b.X, c.X })); x < right; ++x)
					{
						const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
						const float toB = ((px - a.X) * (c.Y - a.Y) - (c.X - a.X) * (py - a.Y)) / area;
						const float toC = ((b.X - a.X) * (py - a.Y) - (px - a.X) * (b.Y - a.Y)) / area;
						if (toB < 0.0f || toC < 0.0f || toB + toC > 1.0f)
							continue;
						auto& depth = At(x, y);
						depth = std::max(depth, a.Z + (b.Z - a.Z) * toB + (c.Z - a.Z) * toC);
					}
			}
		};

		// The views are drawn in this many groups of directions, each with its own buffers, on the workers when given.
		constexpr std::uint32_t Groups = 8;
		static_assert(Directions % Groups == 0);

		// One group's buffers: Seen marks each triangle that any of the group's views shows, Corners holds the mesh's
		// corners as the current view sees them.
		struct GroupViews
		{
			std::vector<std::uint8_t> Seen;
			std::vector<Projected> Corners;
			DepthView View;
		};

		// The mesh and where its views are drawn from.
		struct Viewed
		{
			std::span<const ColorVertex> Vertices;
			std::span<const std::uint32_t> Indices;
			Vec3 Center{};
			float Scale = 0.0f;

			Vec3 Position(std::uint32_t index) const noexcept
			{
				const auto& p = Vertices[index].Position;
				return Vec3{ p[0], p[1], p[2] };
			}

			// Draws the mesh's depths seen from one direction, then marks each triangle that shows in them.
			void Look(std::uint32_t direction, GroupViews& group) const noexcept
			{
				// Points of a Fibonacci spiral on the sphere.
				const float up = 1.0f - (2.0f * static_cast<float>(direction) + 1.0f) / static_cast<float>(Directions);
				const float turn = static_cast<float>(direction) * std::numbers::pi_v<float> * (3.0f - std::sqrt(5.0f));
				const float flat = std::sqrt(1.0f - up * up);
				const Vec3 toward{ flat * std::cos(turn), flat * std::sin(turn), up };
				const Vec3 right = Normalize(Cross(std::abs(up) < 0.9f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 }, toward));
				const Vec3 above = Cross(toward, right);
				auto& projected = group.Corners;
				for (std::size_t vertex = 0; vertex < Vertices.size(); ++vertex)
				{
					const Vec3 p = Position(static_cast<std::uint32_t>(vertex)) - Center;
					projected[vertex] = { Dot(p, right) * Scale + Resolution * 0.5f, Dot(p, above) * Scale + Resolution * 0.5f,
						Dot(p, toward) * Scale };
				}
				// Twice the area a triangle covers, positive when it faces the view; the engine draws front faces only.
				const auto areaOf = [&](std::size_t triangle)
				{
					const auto& a = projected[Indices[triangle * 3]];
					const auto& b = projected[Indices[triangle * 3 + 1]];
					const auto& c = projected[Indices[triangle * 3 + 2]];
					return (b.X - a.X) * (c.Y - a.Y) - (c.X - a.X) * (b.Y - a.Y);
				};
				const std::size_t triangles = Indices.size() / 3;
				std::ranges::fill(group.View.Depths, -std::numeric_limits<float>::max());
				for (std::size_t triangle = 0; triangle < triangles; ++triangle)
					if (const float area = areaOf(triangle); area > 0.0f)
						group.View.Draw(projected[Indices[triangle * 3]], projected[Indices[triangle * 3 + 1]],
							projected[Indices[triangle * 3 + 2]], area);
				for (std::size_t triangle = 0; triangle < triangles; ++triangle)
				{
					const float area = areaOf(triangle);
					if (group.Seen[triangle] != 0 || area <= 0.0f)
						continue;
					const auto& a = projected[Indices[triangle * 3]];
					const auto& b = projected[Indices[triangle * 3 + 1]];
					const auto& c = projected[Indices[triangle * 3 + 2]];
					const float facing = area / Length(Cross(b - a, c - a));
					if (!(facing >= LeastFacing))
						continue;
					// How far the depth may differ from that at the texel's center, half a diagonal away: by the triangle's slope.
					const float slope = std::sqrt(1.0f - std::min(facing * facing, 1.0f)) / facing;
					const float tolerance = slope * std::numbers::sqrt2_v<float> * 0.5f + SameSurface * Resolution;
					for (const auto& share : Samples)
					{
						const Vec3 p = a * share.X + b * share.Y + c * share.Z;
						const auto texel = [](float value)
						{
							return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(Resolution - 1)));
						};
						if (p.Z >= group.View.At(texel(p.X), texel(p.Y)) - tolerance)
						{
							group.Seen[triangle] = 1;
							break;
						}
					}
				}
			}
		};
	}

	std::vector<std::uint32_t> KeepVisibleTriangles(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices,
		JobSystem* workers, std::stop_token stop)
	{
		Vec3 low{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		Vec3 high{ -low.X, -low.Y, -low.Z };
		for (const auto index : indices)
		{
			const auto& p = vertices[index].Position;
			low = { std::min(low.X, p[0]), std::min(low.Y, p[1]), std::min(low.Z, p[2]) };
			high = { std::max(high.X, p[0]), std::max(high.Y, p[1]), std::max(high.Z, p[2]) };
		}
		// The sphere around the mesh's box fills each view.
		const float radius = indices.empty() ? 0.0f : Length(high - low) * 0.5f;
		if (!(radius > 0.0f))
			return { indices.begin(), indices.end() };
		const Viewed viewed{ vertices, indices, (low + high) * 0.5f, static_cast<float>(Resolution) * 0.5f / radius };

		// Every group's buffers are made here, so the views can be drawn without allocating. A triangle counts as seen when
		// any view shows it, so the result does not depend on how the directions are grouped.
		const std::size_t triangles = indices.size() / 3;
		std::array<GroupViews, Groups> groups;
		for (auto& group : groups)
		{
			group.Seen.assign(triangles, 0);
			group.Corners.resize(vertices.size());
			group.View.Depths.resize(std::size_t{ Resolution } * Resolution);
		}
		const auto look = [&](std::uint32_t index) noexcept
		{
			for (std::uint32_t direction = index; direction < Directions && !stop.stop_requested(); direction += Groups)
				viewed.Look(direction, groups[index]);
		};
		if (workers)
			workers->ParallelFor(Groups, look);
		else
			for (std::uint32_t index = 0; index < Groups; ++index)
				look(index);
		if (stop.stop_requested())
			throw std::runtime_error("The search for hidden triangles was stopped");

		std::vector<std::uint32_t> result;
		result.reserve(indices.size());
		for (std::size_t triangle = 0; triangle < triangles; ++triangle)
			if (std::ranges::any_of(groups, [&](const GroupViews& group) { return group.Seen[triangle] != 0; }))
				result.insert(result.end(), indices.begin() + static_cast<std::ptrdiff_t>(triangle * 3),
					indices.begin() + static_cast<std::ptrdiff_t>(triangle * 3 + 3));
		return result;
	}
}
