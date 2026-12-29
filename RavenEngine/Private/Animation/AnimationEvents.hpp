#pragma once

#include "Raven/Animation/AnimationQueries.hpp"

#include <vector>

namespace Raven
{
	// The events of the last fixed step's animations, for the next step's systems.
	class AnimationEvents final : public AnimationQueries
	{
	public:
		std::span<const AnimationEvent> GetEvents() const noexcept override { return Events; }

		// Ordered as AnimationQueries says. Kept between steps, so that filling it allocates only to grow.
		std::vector<AnimationEvent> Events;
	};
}
