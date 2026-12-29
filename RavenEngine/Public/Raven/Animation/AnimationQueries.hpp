#pragma once

#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/ECS/Entity.hpp"

#include <span>

namespace Raven
{
	// A clip of a character's animation graph went past an `event` of its file (docs/AnimationGuide.md): a blow that
	// lands, a foot that touches the ground.
	struct AnimationEvent
	{
		ECS::EntityRef Entity;
		// Compare it with the name in the file: event.Name == "blow".
		AnimationName Name;
	};

	// What the scene's animations tell the game, reached through SystemContext::Animation.
	class AnimationQueries
	{
	public:
		// During a fixed step: the events of the previous step, ordered by persistent ID and, for one character, by layer
		// and then as the file lists them. The same in every run, whatever is on screen. Empty in the Control and Update
		// phases. Borrowed for the current system call.
		virtual std::span<const AnimationEvent> GetEvents() const noexcept = 0;

	protected:
		AnimationQueries() = default;
		~AnimationQueries() = default;
	};
}
