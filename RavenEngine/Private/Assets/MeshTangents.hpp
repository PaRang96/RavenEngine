#pragma once

#include "Raven/Renderer/ColorVertex.hpp"

#include <span>

namespace Raven
{
	// MikkTSpace tangents (docs/VisualQualityDesign.md, T7) for an unindexed triangle list: every three
	// vertices are one triangle, as importers build them before welding. Normal maps baked in Blender,
	// Substance and most tools assume exactly these tangents. Vertices that share a position but get
	// different tangents stay apart when the importer welds afterwards. A triangle without a usable UV
	// layout keeps a tangent perpendicular to its normal.
	void GenerateTangents(std::span<ColorVertex> triangles);
}
