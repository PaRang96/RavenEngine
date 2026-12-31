#pragma once

#include "Raven/Renderer/ColorVertex.hpp"

#include <cstdint>
#include <span>
#include <stop_token>
#include <vector>

namespace Raven
{
	class JobSystem;

	// The triangles of a mesh that can be seen from outside it, looking from every side (docs/CrowdsDesign.md, CR2): a head
	// inside its helmet is left out, a face in the helmet's opening stays. A triangle counts as seen when any of a few
	// points on it is, so one half hidden stays.
	// With workers, the views are drawn on them; the result is the same either way. A stop asked for ends the search
	// early with an exception, as a load whose asset is gone does.
	std::vector<std::uint32_t> KeepVisibleTriangles(std::span<const ColorVertex> vertices, std::span<const std::uint32_t> indices,
		JobSystem* workers = nullptr, std::stop_token stop = {});
}
