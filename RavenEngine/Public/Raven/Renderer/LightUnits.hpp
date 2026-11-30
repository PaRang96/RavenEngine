#pragma once

#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <cmath>

namespace Raven
{
	// Real-world light units (docs/VisualQualityDesign.md, V-D): illuminance in lux, luminance in cd/m²,
	// exposure as EV100 and light color as a color temperature in kelvin.

	// The linear sRGB color of a black body at kelvin (1000 to 40000 K), scaled to luminance 1, so a light
	// keeps its brightness when its temperature changes. Uses Krystek's fit of the Planckian locus.
	inline Vec3 ColorFromTemperature(float kelvin)
	{
		const double t = std::clamp(static_cast<double>(kelvin), 1000.0, 40000.0);
		const double u = (0.860117757 + 1.54118254e-4 * t + 1.28641212e-7 * t * t) /
			(1.0 + 8.42420235e-4 * t + 7.08145163e-7 * t * t);
		const double v = (0.317398726 + 4.22806245e-5 * t + 4.20481691e-8 * t * t) /
			(1.0 - 2.89741816e-5 * t + 1.61456053e-7 * t * t);
		const double denominator = 2.0 * u - 8.0 * v + 4.0;
		const double x = 3.0 * u / denominator;
		const double y = 2.0 * v / denominator;
		const double X = x / y, Y = 1.0, Z = (1.0 - x - y) / y;
		double r = std::max(0.0, 3.2406 * X - 1.5372 * Y - 0.4986 * Z);
		double g = std::max(0.0, -0.9689 * X + 1.8758 * Y + 0.0415 * Z);
		double b = std::max(0.0, 0.0557 * X - 0.2040 * Y + 1.0570 * Z);
		const double luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
		return { static_cast<float>(r / luminance), static_cast<float>(g / luminance), static_cast<float>(b / luminance) };
	}

	// The factor that turns scene luminance in cd/m² into the renderer's exposed values for a camera set to
	// ev100 (the saturation-based exposure of photography, ISO 100): 1 / (1.2 * 2^EV100).
	inline float ExposureFromEv100(float ev100)
	{
		return static_cast<float>(1.0 / (1.2 * std::exp2(static_cast<double>(ev100))));
	}
}
