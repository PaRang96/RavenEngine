#pragma once

#include "Raven/Renderer/ColorVertex.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace Raven
{
	// The triangles of a mesh that can be seen from outside it, looking from every side (docs/CrowdsDesign.md, CR2): a head
	// inside its helmet is left out, a face in the helmet's opening stays. A triangle counts as seen when any of a few
	// points on it is, so one half hidden stays.
	std::vector<std::uint32_t> KeepVisibleTriangles(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices);
}
