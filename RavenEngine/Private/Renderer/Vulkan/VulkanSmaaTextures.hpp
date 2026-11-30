#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Raven
{
	// SMAA's precomputed textures (docs/VisualQualityDesign.md, T18), as tightly packed RGBA8 rows for engine
	// textures: the area texture's two channels in red and green, the search texture's one in red.
	struct SmaaTexturePixels
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		std::vector<std::byte> Pixels;
	};

	SmaaTexturePixels GetSmaaAreaTexture();
	SmaaTexturePixels GetSmaaSearchTexture();
}
