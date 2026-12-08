#pragma once

#include "Physics/PickWorld.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Renderer/RenderWorld.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneProject.hpp"

#include <memory>

namespace Raven
{
	// The world the editor plays in, apart from the edited one (docs/EditorDesign.md, section 3.1, FD-13): its own
	// registry holding the edit registry's schemas, the scene copied from the edited world (or loaded by the game's
	// scene flow), and its own render and pick worlds, so switching between editing and playing never re-syncs either
	// world's mirrors. Members die in reverse order: the pick and render worlds let go of the registry before the
	// scene and the registry go.
	struct PlayWorld
	{
		ECS::Registry Registry;
		std::unique_ptr<Scene> Active;
		// The project scene the play world shows, for the game's scene flow.
		SceneDescription Description;
		RenderWorld Render;
		PickWorld Picking;
	};
}
