#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/Renderer/SceneLighting.hpp"

namespace Raven::ECS
{
	// The scene's sun and sky in real-world units (docs/VisualQualityDesign.md, V-D, V4); the first one in the
	// scene lights it. Units and typical values are on SceneLighting. The camera's exposure is on its
	// CameraComponent. Without a Sky, the sky is computed from the sun, through a clear atmosphere.
	struct LightingComponent : Component
	{
		// Direction in which the sunlight travels, in world space.
		Vec3 Direction{ 0.0f, 0.0f, -1.0f };
		float SunIlluminance = 100000.0f;
		float SunTemperature = 5800.0f;
		float SkyLuminance = 8000.0f;
		float SkyTemperature = 9500.0f;
		// A sky photograph (.hdr) to draw and light with, scaled so its mean luminance is SkyLuminance and
		// turned so its sun lies in the sun's direction; none computes the sky from the sun.
		AssetRef<SkyAsset> Sky;

		// The light with exposure ev100 from the camera that draws the frame.
		SceneLighting GetLighting(float ev100) const
		{
			return { Direction, SunIlluminance, SunTemperature, SkyLuminance, SkyTemperature, ev100 };
		}
		RAVEN_COMPONENT(Raven::ECS::LightingComponent, Direction, SunIlluminance, SunTemperature, SkyLuminance,
			SkyTemperature, Sky);
		RAVEN_COMPONENT_DISPLAY(
			Field("Direction").Label("Sun direction").Direction(),
			Field("SunIlluminance").Label("Sun illuminance").Unit("lx").Range(0.0, 150'000.0).Step(100.0),
			Field("SunTemperature").Label("Sun colour temperature").Unit("K").Range(1'000.0, 20'000.0).Step(100.0),
			Field("SkyLuminance").Label("Sky luminance").Unit("cd/m\u00B2").Range(0.0, 50'000.0).Step(10.0),
			Field("SkyTemperature").Label("Sky colour temperature").Unit("K").Range(1'000.0, 20'000.0).Step(100.0));
	};
}
