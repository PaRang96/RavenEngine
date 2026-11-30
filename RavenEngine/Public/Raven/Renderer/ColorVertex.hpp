#pragma once

#include <cstddef>
#include <type_traits>

namespace Raven
{
	struct ColorVertex
	{
		float Position[3];
		float Color[3];
		float Normal[3]{ 0.0f, 0.0f, 1.0f };
		// UV origin at the top left, as glTF and Vulkan images have it.
		float UV[2]{};
		// The tangent along +U and, in W, the sign of the bitangent (docs/VisualQualityDesign.md, T7):
		// bitangent = cross(normal, tangent) * W. Imported meshes get MikkTSpace tangents.
		float Tangent[4]{ 1.0f, 0.0f, 0.0f, 1.0f };
	};

	static_assert(std::is_standard_layout_v<ColorVertex>);
	static_assert(std::is_trivially_copyable_v<ColorVertex>);
	static_assert(sizeof(ColorVertex) == 60);
	static_assert(offsetof(ColorVertex, Position) == 0);
	static_assert(offsetof(ColorVertex, Color) == 12);
	static_assert(offsetof(ColorVertex, Normal) == 24);
	static_assert(offsetof(ColorVertex, UV) == 36);
	static_assert(offsetof(ColorVertex, Tangent) == 44);
}
