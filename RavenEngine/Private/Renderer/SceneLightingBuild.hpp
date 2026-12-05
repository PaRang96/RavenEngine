#pragma once

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/LocalLightComponent.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/SceneLighting.hpp"

#include <expected>

// Turning scene components into the renderer's lighting terms (docs/VisualQualityDesign.md, V-D and V6), one unit at
// a time: a value outside its range makes that unit fall back alone, with the problem for one log line, and no
// authored value is clamped (FD-06; docs/CodingRules.md, rules 6 and 12).
namespace Raven
{
	// A local light where its entity is, or what keeps it out of the frame.
	std::expected<LocalLight, const char*> MakeLocalLight(const ECS::LocalLightComponent& value, const Mat4& world) noexcept;

	// The camera's look without its grading table, which is an asset the caller resolves.
	SceneLook LookFromCamera(const ECS::CameraComponent& lens) noexcept;
}
