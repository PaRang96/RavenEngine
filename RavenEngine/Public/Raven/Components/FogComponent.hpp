#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

namespace Raven::ECS
{
	// Height fog over the scene (docs/VisualQualityDesign.md, V7), in real-world units; the first one in the scene
	// applies, and a scene without one has no fog. The fog is thickest at and below BaseHeight and thins with height
	// above it; the sun lights it, brightest around the sun, and the sky lights it evenly. Lit and unlit surfaces
	// and the sky are seen through it; sprites are not, since they often mark things the player must see.
	struct FogComponent : Component
	{
		// How far one sees through the fog at its base height, in metres: the distance at which a dark object fades
		// to 2% contrast (meteorological visibility). About 50 for thick fog, 1,000 for mist, 20,000 for haze.
		float VisibilityMeters = 2000.0f;
		// The height in metres where the fog is as thick as VisibilityMeters says.
		float BaseHeight = 0.0f;
		// The metres of height over which the fog thins by half: small keeps it low in valleys, large makes a deep haze.
		float HalvingHeight = 50.0f;
		// The share of light the fog scatters rather than absorbs, per channel (linear): near 1 for white mist, lower
		// and tinted for smoke or dust.
		Vec3 Albedo{ 0.9f, 0.9f, 0.9f };
		// How much the fog brightens around the sun: 0 lights it evenly, 0.9 gives a bright halo.
		float SunScattering = 0.6f;

		RAVEN_COMPONENT(Raven::ECS::FogComponent, VisibilityMeters, BaseHeight, HalvingHeight, Albedo, SunScattering);
		RAVEN_COMPONENT_DISPLAY(
			Field("VisibilityMeters").Label("Visibility").Unit("m").Range(1.0, 1'000'000.0),
			Field("BaseHeight").Label("Base height").Unit("m"),
			Field("HalvingHeight").Label("Halving height").Unit("m").Range(0.1, 100'000.0),
			Field("Albedo").Color(),
			Field("SunScattering").Label("Sun scattering").Range(0.0, 0.95).Slider());
	};
}
