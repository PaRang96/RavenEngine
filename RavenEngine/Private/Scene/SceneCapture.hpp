#pragma once

#include "Raven/Scene/SceneFile.hpp"

#include <span>

namespace Raven
{
	namespace ECS
	{
		class Entity;
	}

	// Copies the given owned entities, every descendant of them, and every registered, non-transient component of
	// those, as CaptureScene does for the whole scene. What the scene kept from its file stays with the scene, so the
	// copy holds none of it: kept rows of these entities come back with them when the same IDs are created again. The
	// editor's history stores destroyed subtrees this way (docs/EditorDesign.md, section 3.2); the cost grows with the
	// copied entities, not with the scene. Throws std::invalid_argument for an entity the scene does not own.
	RAVEN_API SceneFile CaptureEntities(const Scene& scene, std::span<const ECS::Entity> roots);
}
