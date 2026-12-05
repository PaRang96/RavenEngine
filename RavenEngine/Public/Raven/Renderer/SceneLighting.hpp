#pragma once

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/LocalLightComponent.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/LightUnits.hpp"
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
		ECS::CameraToneMapper ToneMapper = ECS::CameraToneMapper::AgX;
		float Contrast = 1.0f;
		float Saturation = 1.0f;
		float WhiteBalance = 6500.0f;
		// The grading table's bindless element, 0 for none.
		std::uint32_t GradingTable = 0;
		// The share of light the lens spreads into a glow (V8, CameraComponent::BloomStrength).
		float BloomStrength = 0.04f;
	};

	// A local light as the renderer draws it (docs/VisualQualityDesign.md, V6): LocalLightComponent's values in
	// world space.
	struct LocalLight
	{
		ECS::LocalLightShape Shape = ECS::LocalLightShape::Point;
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

	// A decal as the renderer draws it (docs/VisualQualityDesign.md, V8): DecalComponent's values and the box it covers.
	struct Decal
	{
		// From the unit box around the origin (-0.5 to 0.5 on each axis) to the world; affine and invertible.
		Mat4 World = Mat4::Identity();
		// Linear tint and opacity.
		Vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		float EmissiveLuminance = 0.0f;
		// The picture's bindless element, 0 for none.
		std::uint32_t Texture = 0;
		std::int32_t SortOrder = 0;
	};

	// The screen mask in the renderer's terms (docs/VisualQualityDesign.md, V8; ScreenMask). Texture 0 is no mask.
	struct SceneMask
	{
		// The grid's bindless element.
		std::uint32_t Texture = 0;
		float MinX = 0.0f;
		float MinY = 0.0f;
		// One over the rectangle's size.
		float InverseSizeX = 1.0f;
		float InverseSizeY = 1.0f;
		float HiddenBrightness = 0.0f;
		float HiddenSaturation = 0.0f;
	};

	// Height fog in the renderer's terms (docs/VisualQualityDesign.md, V7), from a FogComponent. Zero extinction is no fog.
	struct SceneFog
	{
		// The fog's extinction at its base height, per metre.
		float Extinction = 0.0f;
		// How fast the extinction falls with height above the base, per metre.
		float HeightFalloff = 0.0f;
		float BaseHeight = 0.0f;
		// Henyey-Greenstein g of the sun's scattering.
		float SunScattering = 0.0f;
		Vec3 Albedo{ 0.0f, 0.0f, 0.0f };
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
		// The scene's height fog (V7); checked when it is built from its component, not by Validate.
		SceneFog Fog;
		// The scene's local lights, borrowed for the frame.
		std::span<const LocalLight> LocalLights;
		// The scene's decals (V8), borrowed for the frame; checked when they are gathered, not by Validate.
		std::span<const Decal> Decals;
		// The game's screen mask (V8); checked when the game sets it.
		SceneMask Mask;

		void Validate() const
		{
			using namespace LightLimits;
			const auto within = [](float value, float low, float high) { return std::isfinite(value) && value >= low && value <= high; };
			for (const float value : { SunIlluminance, SkyLuminance })
				if (!within(value, 0.0f, MaxIlluminance))
					throw std::invalid_argument("Sun illuminance and sky luminance must be between 0 and 10,000,000");
			for (const float value : { SunTemperature, SkyTemperature })
				if (!within(value, MinKelvin, MaxKelvin))
					throw std::invalid_argument("Light color temperatures must be between 1,000 and 40,000 K");
			if (!within(ExposureEv100, MinEv100, MaxEv100))
				throw std::invalid_argument("Exposure must be between EV100 -16 and 32");
			if (!within(Look.Compensation, -MaxCompensation, MaxCompensation) || !within(Look.MinEv100, MinEv100, MaxEv100) ||
				!within(Look.MaxEv100, MinEv100, MaxEv100) || Look.MinEv100 > Look.MaxEv100 ||
				!within(Look.AdaptationSeconds, 0.0f, MaxAdaptationSeconds))
				throw std::invalid_argument("Automatic exposure needs compensation within 16 EV, limits between EV100 -16 and 32 "
					"in order, and an adaptation of 0 to 60 seconds");
			if (Look.ToneMapper > ECS::CameraToneMapper::Aces || !within(Look.Contrast, MinContrast, MaxContrast) ||
				!within(Look.Saturation, 0.0f, MaxSaturation) || !within(Look.WhiteBalance, MinKelvin, MaxKelvin) ||
				!within(Look.BloomStrength, 0.0f, 1.0f))
				throw std::invalid_argument("The camera's look needs a known tone mapper, contrast 0.1 to 4, saturation 0 to 4, "
					"white balance 1,000 to 40,000 K and bloom strength 0 to 1");
			Normalize(Direction);
		}
	};
}
