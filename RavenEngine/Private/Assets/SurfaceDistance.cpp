#include "Assets/SurfaceDistance.hpp"

#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
		// The share of the surface that must stay within the distance. At this share, LODs the engine makes measure as their
		// simplifier says (docs/CrowdsDesign.md, CR2), so both kinds switch alike.
		constexpr double Share = 0.95;
		// Triangles looked at, evenly spread over a mesh with more.
		constexpr std::size_t MostTriangles = 16384;

		Vec3 At(std::span<const ColorVertex> vertices, std::uint32_t index) noexcept
		{
			const auto& p = vertices[index].Position;
			return { p[0], p[1], p[2] };
		}

		float Along(const Vec3& value, std::size_t axis) noexcept
		{
			return axis == 0 ? value.X : axis == 1 ? value.Y : value.Z;
		}

		// The squared distance from a point to a triangle: to its plane where the point is over it, else to its nearest edge.
		float DistanceSquared(const Vec3& point, const std::array<Vec3, 3>& corners) noexcept
		{
			const auto normal = Cross(corners[1] - corners[0], corners[2] - corners[0]);
			const float area = Dot(normal, normal);
			bool over = area > 0.0f;
			float nearest = std::numeric_limits<float>::infinity();
			for (std::size_t corner = 0; corner < 3; ++corner)
			{
				const auto edge = corners[(corner + 1) % 3] - corners[corner];
				const auto to = point - corners[corner];
				over = over && Dot(Cross(edge, to), normal) >= 0.0f;
				const float length = Dot(edge, edge);
				const auto off = to - edge * (length > 0.0f ? std::clamp(Dot(to, edge) / length, 0.0f, 1.0f) : 0.0f);
				nearest = std::min(nearest, Dot(off, off));
			}
			if (!over)
				return nearest;
			const float height = Dot(point - corners[0], normal);
			return height * height / area;
		}

		// Boxes around triangles, each split in half along its longest side.
		class TriangleTree
		{
		public:
			TriangleTree(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices)
			{
				m_Triangles.reserve(indices.size() / 3);
				for (std::size_t corner = 0; corner + 2 < indices.size(); corner += 3)
					m_Triangles.push_back({ At(vertices, indices[corner]), At(vertices, indices[corner + 1]),
						At(vertices, indices[corner + 2]) });
				Split(0, m_Triangles.size());
			}

			// The squared distance to the nearest triangle.
			float Nearest(const Vec3& point) const
			{
				float nearest = std::numeric_limits<float>::infinity();
				Visit(0, point, nearest);
				return nearest;
			}

		private:
			static constexpr std::size_t LeafTriangles = 4;

			struct Node
			{
				Vec3 Low{};
				Vec3 High{};
				std::size_t First = 0;
				std::size_t Count = 0;
				// The second child; the first follows its parent. 0 for a leaf.
				std::size_t Second = 0;
			};

			std::size_t Split(std::size_t first, std::size_t count)
			{
				const auto index = m_Nodes.size();
				Node node{ m_Triangles[first][0], m_Triangles[first][0], first, count, 0 };
				for (std::size_t triangle = first; triangle < first + count; ++triangle)
					for (const auto& corner : m_Triangles[triangle])
					{
						node.Low = { std::min(node.Low.X, corner.X), std::min(node.Low.Y, corner.Y), std::min(node.Low.Z, corner.Z) };
						node.High = { std::max(node.High.X, corner.X), std::max(node.High.Y, corner.Y), std::max(node.High.Z, corner.Z) };
					}
				m_Nodes.push_back(node);
				if (count <= LeafTriangles)
					return index;
				const auto size = node.High - node.Low;
				const std::size_t axis = size.X >= size.Y && size.X >= size.Z ? 0 : size.Y >= size.Z ? 1 : 2;
				const auto middle = [axis](const std::array<Vec3, 3>& corners)
				{
					return Along(corners[0], axis) + Along(corners[1], axis) + Along(corners[2], axis);
				};
				const auto begin = m_Triangles.begin() + static_cast<std::ptrdiff_t>(first);
				const auto half = count / 2;
				std::nth_element(begin, begin + static_cast<std::ptrdiff_t>(half), begin + static_cast<std::ptrdiff_t>(count),
					[&](const auto& left, const auto& right) { return middle(left) < middle(right); });
				Split(first, half);
				const auto second = Split(first + half, count - half);
				m_Nodes[index].Second = second;
				return index;
			}

			static float BoxDistance(const Node& node, const Vec3& point) noexcept
			{
				const Vec3 off{ std::max({ node.Low.X - point.X, 0.0f, point.X - node.High.X }),
					std::max({ node.Low.Y - point.Y, 0.0f, point.Y - node.High.Y }),
					std::max({ node.Low.Z - point.Z, 0.0f, point.Z - node.High.Z }) };
				return Dot(off, off);
			}

			void Visit(std::size_t index, const Vec3& point, float& nearest) const
			{
				const auto& node = m_Nodes[index];
				if (node.Second == 0)
				{
					for (std::size_t triangle = node.First; triangle < node.First + node.Count; ++triangle)
						nearest = std::min(nearest, DistanceSquared(point, m_Triangles[triangle]));
					return;
				}
				std::array<std::size_t, 2> children{ index + 1, node.Second };
				std::array<float, 2> distances{ BoxDistance(m_Nodes[children[0]], point), BoxDistance(m_Nodes[children[1]], point) };
				if (distances[1] < distances[0])
				{
					std::swap(children[0], children[1]);
					std::swap(distances[0], distances[1]);
				}
				for (std::size_t child = 0; child < children.size(); ++child)
					if (distances[child] < nearest)
						Visit(children[child], point, nearest);
			}

			std::vector<std::array<Vec3, 3>> m_Triangles;
			std::vector<Node> m_Nodes;
		};
	}

	float StrayDistance(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> from,
		std::span<const std::uint32_t> to)
	{
		if (from.size() < 3 || to.size() < 3)
			return 0.0f;
		const TriangleTree tree(vertices, to);
		// Squared, and below 0 for a vertex not asked yet.
		std::vector<float> corners(vertices.size(), -1.0f);
		struct Piece
		{
			float Distance = 0.0f;
			double Area = 0.0;
		};
		std::vector<Piece> pieces;
		const std::size_t step = (from.size() / 3 + MostTriangles - 1) / MostTriangles;
		double area = 0.0;
		for (std::size_t first = 0; first + 2 < from.size(); first += step * 3)
		{
			const std::array<Vec3, 3> points{ At(vertices, from[first]), At(vertices, from[first + 1]), At(vertices, from[first + 2]) };
			// A triangle strays as far as the farthest of its corners and its middle.
			Piece piece{ tree.Nearest((points[0] + points[1] + points[2]) * (1.0f / 3.0f)), 0.0 };
			for (std::size_t corner = 0; corner < 3; ++corner)
			{
				auto& distance = corners[from[first + corner]];
				if (distance < 0.0f)
					distance = tree.Nearest(points[corner]);
				piece.Distance = std::max(piece.Distance, distance);
			}
			const auto normal = Cross(points[1] - points[0], points[2] - points[0]);
			piece.Area = std::sqrt(Dot(normal, normal));
			area += piece.Area;
			pieces.push_back(piece);
		}
		std::sort(pieces.begin(), pieces.end(), [](const Piece& left, const Piece& right) { return left.Distance < right.Distance; });
		double within = 0.0;
		for (const auto& piece : pieces)
			if (within += piece.Area; within >= Share * area)
				return std::sqrt(piece.Distance);
		return std::sqrt(pieces.back().Distance);
	}
}
