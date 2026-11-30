#pragma once

#include "Raven/Math/Transform.hpp"

#include <cstdint>
#include <vector>

namespace Raven
{
	// A decoded sky photograph (docs/VisualQualityDesign.md, V4): a high-dynamic-range equirectangular image,
	// twice as wide as tall. Row 0 is the zenith and the last row the nadir; column 0.5 * Width looks along +X,
	// and azimuth grows toward +Y as columns decrease, so the sky is seen unmirrored from inside.
	struct SkyImage
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		// Linear RGBA as half-precision floats, row by row.
		std::vector<std::uint16_t> Pixels;
		// The sky's mean luminance over the sphere, with the sun capped at ClampLuminance, in the image's units.
		float AverageLuminance = 1.0f;
		// Texels brighter than this are the sun: lighting leaves them out, since the scene's sun casts that
		// light itself.
		float ClampLuminance = 1.0f;
		// Toward the image's brightest point, in its own frame: where its sun is.
		Vec3 SunDirection{ 0.0f, 0.0f, 1.0f };
	};
}
