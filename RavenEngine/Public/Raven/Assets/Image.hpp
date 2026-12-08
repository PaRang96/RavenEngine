#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace Raven
{
	struct ImageLoadOptions
	{
		// Applies in development builds; disable for deliberately non-power-of-two assets.
		bool WarnIfNonPowerOfTwo = true;
	};

	struct ImageData
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		// Tightly packed RGBA8, top row first, with straight (unassociated) alpha.
		std::vector<std::byte> Pixels;
	};
}
