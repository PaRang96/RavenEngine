#pragma once

#include "Raven/Math/Transform.hpp"

#include <array>
#include <cmath>
#include <stdexcept>

namespace Raven
{
	class ViewFrustum
	{
	public:
		static constexpr std::size_t PlaneCount = 6;

		explicit ViewFrustum(const Mat4& viewProjection)
		{
			// Vulkan clip volume: -w <= x,y <= w and 0 <= z <= w.
			for (std::size_t column = 0; column < 4; ++column)
			{
				const double w = viewProjection(3, column);
				m_Planes[0][column] = w + viewProjection(0, column);
				m_Planes[1][column] = w - viewProjection(0, column);
				m_Planes[2][column] = w + viewProjection(1, column);
				m_Planes[3][column] = w - viewProjection(1, column);
				m_Planes[4][column] = viewProjection(2, column);
				m_Planes[5][column] = w - viewProjection(2, column);
			}
			for (auto& plane : m_Planes)
			{
				const double length = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
				if (!std::isfinite(length) || !std::isfinite(plane[3]))
					throw std::invalid_argument("Camera frustum planes must be finite");
				// A very distant far plane can round to an unbounded plane in float projection math.
				// Preserve the GPU clip volume conservatively instead of rejecting a valid camera.
				if (length == 0.0)
					continue;
				for (double& value : plane)
					value /= length;
			}
		}

		// Normalized planes, also uploaded for GPU culling (docs/GpuDrivenDesign.md, G5).
		const std::array<std::array<double, 4>, PlaneCount>& GetPlanes() const noexcept { return m_Planes; }

	private:
		std::array<std::array<double, 4>, PlaneCount> m_Planes{};
	};
}
