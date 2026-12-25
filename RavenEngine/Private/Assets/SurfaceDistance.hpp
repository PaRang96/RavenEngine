#pragma once

#include "Raven/Renderer/ColorVertex.hpp"

#include <cstdint>
#include <span>

namespace Raven
{
	// How far some triangles stray from others of the same vertices, in the mesh's units: the distance that 95% of the
	// surface of `from` stays within, measured to the surface of `to`. A small piece that is missing does not count for the
	// whole. 0 when either is empty.
	float StrayDistance(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> from,
		std::span<const std::uint32_t> to);
}
