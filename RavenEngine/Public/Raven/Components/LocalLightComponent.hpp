#pragma once

#include "Raven/ECS/Component.hpp"

#include <cstdint>

namespace Raven::ECS
{
	// The shape a local light shines from (docs/VisualQualityDesign.md, V6). Pinned values, only appended.
	enum class LocalLightShape : std::uint8_t
	{
		// A point, in every direction: torches, lamps, fires, spells.
		Point = 0,
		// A ball of Radius, in every direction; larger balls give softer, broader highlights on shiny surfaces.
		Sphere = 1,
		// A point, in a cone along the entity's forward (+Y) axis: flashlights, street lamps, headlights.
		Spot = 2,
		// A Width x Height panel facing the entity's forward (+Y) axis, its width along +X: windows, screens, signs.
		Rect = 3,
	};

	// A light at the entity's world position, in real-world units (docs/VisualQualityDesign.md, V6): its output
	// in lumens, as printed on a bulb's box (a candle about 12, a household bulb 800, a car headlight 1,500), its
	// color as a temperature in kelvin (a torch about 1,900, a warm bulb 2,700), and the range in metres beyond
	// which it lights nothing.
	struct LocalLightComponent : Component
	{
		LocalLightShape Shape = LocalLightShape::Point;
		float Lumens = 800.0f;
		float Temperature = 2700.0f;
		float Range = 10.0f;
		// Sphere: the ball's radius in metres.
		float Radius = 0.05f;
		// Spot: half-angles of the full-brightness core and of the edge where the light ends.
		float InnerAngleRadians = 0.35f;
		float OuterAngleRadians = 0.6f;
		// Rect: the panel's size in metres.
		float Width = 1.0f;
		float Height = 1.0f;
		// Whether it may cast shadows; how many shadowed lights draw them each frame, and which, is the renderer's
		// budget (docs/VisualQualityDesign.md, V6b). A rect casts as a wide spot along its forward axis.
		bool CastShadows = false;

		RAVEN_COMPONENT(Raven::ECS::LocalLightComponent, Shape, Lumens, Temperature, Range, Radius, InnerAngleRadians,
			OuterAngleRadians, Width, Height, CastShadows);
		RAVEN_COMPONENT_DISPLAY(
			Field("Shape").Choices("Point, Sphere, Spot, Rectangle"),
			Field("Lumens").Label("Luminous power").Unit("lm").Range(0.0, 1'000'000.0).Step(10.0),
			Field("Temperature").Label("Colour temperature").Unit("K").Range(1'000.0, 20'000.0).Step(100.0),
			Field("Range").Unit("m").Range(0.01, 10'000.0),
			Field("Radius").Unit("m").Range(0.0, 100.0),
			Field("InnerAngleRadians").Label("Inner angle").Angle().Range(0.0, 179.0).Step(1.0),
			Field("OuterAngleRadians").Label("Outer angle").Angle().Range(0.0, 179.0).Step(1.0),
			Field("Width").Unit("m").Range(0.0, 1'000.0),
			Field("Height").Unit("m").Range(0.0, 1'000.0),
			Field("CastShadows").Label("Cast shadows"));
	};
}
