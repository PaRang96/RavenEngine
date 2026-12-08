#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>

namespace Raven::ECS
{
	// Where an outline shows (docs/VisualQualityDesign.md, V8). Pinned values, only appended.
	enum class OutlineVisibility : std::uint8_t
	{
		// Around the parts of the object the camera sees: a selection or hover highlight.
		Visible = 0,
		// Around the whole object, through whatever stands in front of it: a unit behind a building.
		Always = 1,
	};

	// A line of constant width on the screen around a static mesh (docs/VisualQualityDesign.md, V8, T17): selection,
	// hover and interaction highlights. Add it to an entity with a StaticMeshComponent and remove it to take the outline
	// away. Outlined objects that touch on the screen share one outline. Sprites are not outlined.
	struct OutlineComponent : Component
	{
		// The color the line shows on the screen, after tone mapping (sRGB values from 0 to 1); A is unused.
		Vec4 Color{ 1.0f, 0.75f, 0.2f, 1.0f };
		// The line's width in pixels of the output, from 1 to 8.
		float WidthPixels = 2.0f;
		OutlineVisibility Visibility = OutlineVisibility::Visible;

		RAVEN_COMPONENT(Raven::ECS::OutlineComponent, Color, WidthPixels, Visibility);
		RAVEN_COMPONENT_DISPLAY(
			Field("Color").Label("Colour").Color(),
			Field("WidthPixels").Label("Width").Unit("px").Range(0.0, 32.0).Step(0.5),
			Field("Visibility").Choices("Visible, Always"));
	};
}
