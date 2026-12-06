#pragma once

#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <cmath>

namespace Raven
{
	// Real-world light units (docs/VisualQualityDesign.md, V-D): illuminance in lux, luminance in cd/m²,
	// exposure as EV100 and light color as a color temperature in kelvin.

	// The ranges the engine accepts for lighting values; values outside are rejected, never clamped
	// (docs/CodingRules.md, rule 6). Designer-visible: docs/LightingGuide.md lists them.
	namespace LightLimits
	{
		// Color temperature: from a match flame (about 1,700 K) and below, to a clear blue sky.
		inline constexpr float MinKelvin = 1000.0f;
		inline constexpr float MaxKelvin = 40000.0f;
		// Sun illuminance (lux) and sky luminance (cd/m²): ten times the brightest real sun.
		inline constexpr float MaxIlluminance = 1.0e7f;
		// Camera exposure: a moonless night to well past the brightest daylight.
		inline constexpr float MinEv100 = -16.0f;
		inline constexpr float MaxEv100 = 32.0f;
		inline constexpr float MaxCompensation = 16.0f;
		inline constexpr float MaxAdaptationSeconds = 60.0f;
		inline constexpr float MinContrast = 0.1f;
		inline constexpr float MaxContrast = 4.0f;
		inline constexpr float MaxSaturation = 4.0f;
		// Local lights: a lighthouse lamp's output, a range across a city, a ball the size of a building, cones up
		// to a hemisphere, panels up to a stadium screen.
		inline constexpr float MaxLumens = 1.0e9f;
		inline constexpr float MinRange = 0.01f;
		inline constexpr float MaxRange = 1.0e5f;
		inline constexpr float MaxRadius = 100.0f;
		inline constexpr float MaxConeHalfAngle = 1.57f;
		inline constexpr float MinOuterHalfAngle = 0.001f;
		inline constexpr float MinPanelSize = 0.001f;
		inline constexpr float MaxPanelSize = 1000.0f;
		// Fog: from a fog so thick one sees a metre to a haze that hides only distant mountains; a fog layer from a
		// few centimetres to a whole sky deep; a halo no tighter than Henyey-Greenstein's stable range.
		inline constexpr float MinFogVisibility = 1.0f;
		inline constexpr float MaxFogVisibility = 1.0e6f;
		inline constexpr float MinFogHalvingHeight = 0.1f;
		inline constexpr float MaxFogHalvingHeight = 1.0e5f;
		inline constexpr float MaxFogSunScattering = 0.95f;
		// Emitted luminance (cd/m²) of materials and decals: past the sun's disc.
		inline constexpr float MaxEmissiveLuminance = 1.0e9f;
	}

	// The linear sRGB color of a black body at kelvin (LightLimits::MinKelvin to MaxKelvin), scaled to luminance 1, so
	// a light keeps its brightness when its temperature changes. Uses Krystek's fit of the Planckian locus.
	inline Vec3 ColorFromTemperature(float kelvin)
	{
		// Callers pass validated values; the clamp only keeps the fit inside its range.
		const double t = std::clamp(static_cast<double>(kelvin), static_cast<double>(LightLimits::MinKelvin),
			static_cast<double>(LightLimits::MaxKelvin));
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
