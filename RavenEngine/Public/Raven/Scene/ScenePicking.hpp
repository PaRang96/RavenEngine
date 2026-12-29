#pragma once

#include "Raven/ECS/Entity.hpp"
#include "Raven/Platform/Input.hpp"

namespace Raven
{
	// What a press or release of the left or right mouse button hit on the presented frame (SystemContext::Picks), in
	// the order they happened. Picking runs on Jolt against the static meshes as drawn (docs/GameServicesDesign.md,
	// FD-34; docs/Physics.md#picking). A press or release that hits nothing brings no pick. A click is a press and its
	// release; a game tells a click from a drag by how far apart their pixels are (docs/CrowdsDesign.md, section 19).
	struct PickHit
	{
		ECS::Entity Entity;
		// Along the normalized pick ray, in meters.
		float Distance = 0.0f;
		// Where the ray meets it, in world space.
		Vec3 Point{};
		MouseButton Button = MouseButton::Left;
		// A release rather than a press.
		bool Released = false;
		// The pixel in the view (GameServices::GetPresentedView), from its top left, with a pixel's middle at +0.5.
		double ViewX = 0.0;
		double ViewY = 0.0;
	};
}
