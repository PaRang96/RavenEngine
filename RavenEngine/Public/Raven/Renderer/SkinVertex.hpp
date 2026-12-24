#pragma once

#include <array>
#include <cstdint>

namespace Raven
{
	// Per vertex of a skinned mesh, beside its ColorVertex (docs/SkeletalAnimationDesign.md, T4): up to four entries of
	// the mesh's palette and their weights in 255ths, summing to 255. Unused entries have weight 0. The skinning
	// program reads the same eight bytes (Shaders/Skinning.comp.hlsl).
	struct SkinVertex
	{
		std::array<std::uint8_t, 4> Joints{};
		std::array<std::uint8_t, 4> Weights{};

		bool operator==(const SkinVertex&) const = default;
	};

	static_assert(sizeof(SkinVertex) == 8);
}
