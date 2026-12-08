#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>

namespace Raven::ECS
{
	// A picture projected onto the lit surfaces inside a box (docs/VisualQualityDesign.md, V8, T17): selection circles,
	// ground markers, scorch marks, paint and signs. The box is the entity's: one metre on each side around its
	// position, sized, turned and placed by its world transform, so a scale of (2, 2, 0.5) covers 2 x 2 m of ground
	// and reaches 0.25 m above and below the entity. The picture faces down the box's -Z axis, its width along +X and
	// its top toward +Y, and covers every lit surface inside the box: the ground and whatever stands in it, fading
	// where a surface turns away from the box's Z axis and near the box's top and bottom. Only lit surfaces take
	// decals; the picture changes their base color and adds light, not their shape or shininess.
	struct DecalComponent : Component
	{
		// The picture; its alpha is the coverage. None projects the color evenly over the whole box.
		AssetRef<TextureAsset> Texture;
		// Linear RGB tint, 0 to 1, multiplied with the picture; A is the opacity, 0 to 1.
		Vec4 Color{ 1.0f, 1.0f, 1.0f, 1.0f };
		// Light the picture gives off where it covers, in cd/m² at full color, from 0 (none) up. How bright it looks
		// depends on the camera's exposure: about 2 glows at night, 300 in a lit interior, 70,000 in full sun
		// (docs/LightingGuide.md).
		float EmissiveLuminance = 0.0f;
		// Where decals overlap, a higher order is drawn over a lower one; equal orders keep no fixed order.
		std::int32_t SortOrder = 0;

		RAVEN_COMPONENT(Raven::ECS::DecalComponent, Texture, Color, EmissiveLuminance, SortOrder);
		RAVEN_COMPONENT_DISPLAY(
			Field("Color").Label("Colour").Color(),
			Field("EmissiveLuminance").Label("Emissive luminance").Unit("cd/m\u00B2").Range(0.0, 1'000'000.0),
			Field("SortOrder").Label("Sort order"));
	};
}
