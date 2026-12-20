#pragma once

#include "Raven/ECS/Component.hpp"

#include <cstdint>
#include <string_view>

namespace Raven
{
	// The editor's two settings levels (docs/EditorDesign.md, section 3.3, T8), in the user-data text format, so they
	// migrate by field name like player data.
	//
	// The user's, for every game: one file in the user's own Raven folder (ApplicationConfig::UserSettingsRoot). It
	// holds the engine's keys, the developer and editor contexts' (Input/InputBindingsFile.hpp), and the recovery-copy
	// limits (EditorUserSettings); interface scale, density, language and the viewport join it with the features that use
	// them.
	inline constexpr std::string_view UserSettingsFile = "Settings";

	// The user's recovery-copy limits (section 3.7), in the user's settings file: a copy about every interval while
	// there are unsaved edits, at most `RecoveryCopies` per scene, none older than `RecoveryDays`.
	struct EditorUserSettings : ECS::Component
	{
		float RecoveryIntervalSeconds = 60.0f;
		std::uint32_t RecoveryCopies = 5;
		std::uint32_t RecoveryDays = 14;

		RAVEN_COMPONENT(Raven::EditorUserSettings, RecoveryIntervalSeconds, RecoveryCopies, RecoveryDays);
	};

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
