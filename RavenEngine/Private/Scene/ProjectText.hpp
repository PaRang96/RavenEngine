#pragma once

#include "Core/GraphicsSettingsFile.hpp"
#include "Raven/Scene/SceneProject.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace Raven::ProjectText
{
	// The first line of every project file the engine and its tools write (docs/SceneWorkflow.md).
	inline constexpr std::string_view Header = "raven-project 3";

	// `fixed-step <Hz>`: below 10 Hz a step is longer than a frame at any playable rate, so input and
	// motion stutter even with interpolation; above 480 Hz the steps alone take most of a frame on the
	// minimum-spec laptop, with no gain any player can see.
	inline constexpr double MinFixedStepRate = 10.0;
	inline constexpr double MaxFixedStepRate = 480.0;

	// `physics-limits`: below 16 Jolt's broad phase and contact cache stop being useful; 4194304 (2^22)
	// stays under Jolt's body index limit (2^23 - 1) with room to spare, and a world that size already
	// needs gigabytes of physics memory.
	inline constexpr std::int64_t MinPhysicsCapacity = 16;
	inline constexpr std::int64_t MaxPhysicsCapacity = 4194304;

	// The settings records a project needs, in the shortest exact number form, so decoding the text
	// gives back the same settings. Records equal to the defaults are left out.
	inline std::string FormatSettings(const ProjectSettings& settings)
	{
		std::string text;
		const ProjectSettings defaults;
		if (settings.FixedStepRate != defaults.FixedStepRate)
			text += std::format("fixed-step {}\n", settings.FixedStepRate);
		if (!(settings.Physics == defaults.Physics))
			text += std::format("physics-limits {} {} {}\n", settings.Physics.Bodies, settings.Physics.BodyPairs,
				settings.Physics.ContactConstraints);
		if (settings.GraphicsDefaults)
			text += FormatGraphicsDefaults(*settings.GraphicsDefaults);
		if (settings.SourceLanguage != defaults.SourceLanguage)
			text += std::format("source-language {}\n", settings.SourceLanguage);
		return text;
	}
}
