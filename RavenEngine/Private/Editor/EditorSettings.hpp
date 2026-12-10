#pragma once

#include "Raven/ECS/Component.hpp"

#include <string_view>

namespace Raven
{
	// The editor's two settings levels (docs/EditorDesign.md, section 3.3, T8), in the user-data text format, so they
	// migrate by field name like player data.
	//
	// The user's, for every game: one file in the user's own Raven folder (ApplicationConfig::UserSettingsRoot). It
	// holds the engine's keys, the developer and editor contexts' (Input/InputBindingsFile.hpp); interface scale,
	// density, language, the viewport and the recovery-copy limits join it with the features that use them.
	inline constexpr std::string_view UserSettingsFile = "Settings";

	// The game's, in its folder under version control (ApplicationConfig::GameSettingsRoot), so a team shares them.
	inline constexpr std::string_view GameSettingsFile = "EditorSettings";

	struct EditorGameSettings : ECS::Component
	{
		// Snapping steps of the move, rotate and scale handles (section 3.5): metres, degrees and a factor.
		float MoveSnap = 0.5f;
		float RotateSnapDegrees = 15.0f;
		float ScaleSnap = 0.1f;

		RAVEN_COMPONENT(Raven::EditorGameSettings, MoveSnap, RotateSnapDegrees, ScaleSnap);
	};
}
