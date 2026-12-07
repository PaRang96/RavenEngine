#pragma once

#include "Raven/Platform/Input.hpp"

// The one table from macOS virtual key codes (NSEvent.keyCode, kVK_*) to Raven keys, shared by input
// translation (CocoaInput.mm) and key names (MacKeyNames.cpp).
namespace Raven::Platform
{
	// The largest virtual key code macOS assigns; codes run from 0 to this.
	inline constexpr unsigned short MaxMacKeyCode = 0x7F;

	Key TranslateMacKeyCode(unsigned short code) noexcept;
}
