#pragma once

#include "Platform/PlatformCapabilities.hpp"
#include "Raven/Platform/Input.hpp"

namespace Raven
{
	// The modifier of editing shortcuts (select all, copy, paste, undo): Command on macOS, Control elsewhere.
	inline constexpr Modifier ShortcutModifier =
		Platform::Capabilities.CommandKeyShortcuts ? Modifier::Super : Modifier::Control;
	// The modifier that moves and deletes by words in text: Option on macOS, Control elsewhere.
	inline constexpr Modifier WordModifier = Platform::Capabilities.CommandKeyShortcuts ? Modifier::Alt : Modifier::Control;
}
