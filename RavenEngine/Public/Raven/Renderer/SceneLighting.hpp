#pragma once

#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/SkyImage.hpp"

#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>

namespace Raven
{
	// How the camera turns the frame's light into display colors (docs/VisualQualityDesign.md, V5); the camera
	// component's settings, with its grading table resolved.
	struct SceneLook
	{
		// Automatic exposure, within the EV100 range, offset by Compensation; otherwise SceneLighting's exposure.
		bool AutoExposure = false;
		float Compensation = 0.0f;
		float MinEv100 = -4.0f;
		float MaxEv100 = 18.0f;
		float AdaptationSeconds = 1.0f;
		// 0 AgX, 1 Neutral, 2 ACES (CameraToneMapper).
		std::uint32_t ToneMapper = 0;
		float Contrast = 1.0f;
		float Saturation = 1.0f;
		float WhiteBalance = 6500.0f;
		// The grading table's bindless element, 0 for none.
		std::uint32_t GradingTable = 0;
	};

	// A local light as the renderer draws it (docs/VisualQualityDesign.md, V6): LocalLightComponent's values in
	// world space.
	struct LocalLight
	{
		// LocalLightShape: 0 point, 1 sphere, 2 spot, 3 rect.
		std::uint32_t Shape = 0;
		Vec3 Position;
		// Where a spot or rect light faces, and a rect's width axis; unit vectors.
		Vec3 Forward{ 0.0f, 1.0f, 0.0f };
		Vec3 Right{ 1.0f, 0.0f, 0.0f };
		// The color at luminance 1, from the light's temperature.
		Vec3 Color{ 1.0f, 1.0f, 1.0f };
		float Lumens = 0.0f;
		float Range = 0.0f;
		float Radius = 0.0f;
		float InnerAngle = 0.0f;
		float OuterAngle = 0.0f;
		float Width = 0.0f;
		float Height = 0.0f;
		bool CastShadows = false;
	};

	// The light a frame is drawn with, in real-world units (docs/VisualQualityDesign.md, V-D, V4): the sun, the
	// sky, and the camera's exposure. The sky is a photograph when Sky is set, scaled to SkyLuminance; otherwise
	// it is computed from the sun through a clear atmosphere. SkyLuminance and SkyTemperature also light every
	// surface evenly while a photograph is still loading.
	struct SceneLighting
	{
		// Direction in which the sunlight travels, in world space.
		Vec3 Direction{ 0.0f, 0.0f, -1.0f };
		// Illuminance on a surface facing the sun, in lux: about 100,000 at a clear noon, 10,000 overcast,
		// 1,000 at sunset, 0.3 under a full moon; 0 for no sun.
		float SunIlluminance = 100000.0f;
		// Color temperature in kelvin: about 5,800 at noon, 3,500 at sunset, 4,100 for moonlight.
		float SunTemperature = 5800.0f;
		// Mean luminance of the sky in cd/m²: about 8,000 for a clear day, 2,000 overcast, 0.05 on a moonlit night.
		float SkyLuminance = 8000.0f;
		float SkyTemperature = 9500.0f;
		// The camera's exposure in EV100: about 15 in sunlight, 12 overcast, 7 indoors, 0 on a moonlit night.
		float ExposureEv100 = 15.0f;
		// The decoded sky photograph, when the light names one and it has loaded.
		std::shared_ptr<const SkyImage> Sky;
		// Whether the light names a photograph, loaded or not.
		bool UsesSkyImage = false;
		// The camera's look.
		SceneLook Look;
		// The scene's local lights, borrowed for the frame.
		std::span<const LocalLight> LocalLights;

		void Validate() const
		{
			for (const float value : { SunIlluminance, SkyLuminance })
				if (!std::isfinite(value) || value < 0.0f || value > 1.0e7f)
					throw std::invalid_argument("Sun illuminance and sky luminance must be between 0 and 10,000,000");
			for (const float value : { SunTemperature, SkyTemperature })
				if (!std::isfinite(value) || value < 1000.0f || value > 40000.0f)
					throw std::invalid_argument("Light color temperatures must be between 1,000 and 40,000 K");
			if (!std::isfinite(ExposureEv100) || ExposureEv100 < -16.0f || ExposureEv100 > 32.0f)
				throw std::invalid_argument("Exposure must be between EV100 -16 and 32");
			if (!std::isfinite(Look.Compensation) || std::abs(Look.Compensation) > 16.0f || !std::isfinite(Look.MinEv100) ||
				!std::isfinite(Look.MaxEv100) || Look.MinEv100 < -16.0f || Look.MaxEv100 > 32.0f || Look.MinEv100 > Look.MaxEv100 ||
				!std::isfinite(Look.AdaptationSeconds) || Look.AdaptationSeconds < 0.0f || Look.AdaptationSeconds > 60.0f)
				throw std::invalid_argument("Automatic exposure needs compensation within 16 EV, limits between EV100 -16 and 32 "
					"in order, and an adaptation of 0 to 60 seconds");
			if (Look.ToneMapper > 2 || !std::isfinite(Look.Contrast) || Look.Contrast < 0.1f || Look.Contrast > 4.0f ||
				!std::isfinite(Look.Saturation) || Look.Saturation < 0.0f || Look.Saturation > 4.0f ||
				!std::isfinite(Look.WhiteBalance) || Look.WhiteBalance < 1000.0f || Look.WhiteBalance > 40000.0f)
				throw std::invalid_argument("The camera's look needs a known tone mapper, contrast 0.1 to 4, saturation 0 to 4 "
					"and white balance 1,000 to 40,000 K");
			Normalize(Direction);
		}
	};
}
