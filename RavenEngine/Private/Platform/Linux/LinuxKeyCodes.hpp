#pragma once

#include <xcb/xcb.h>
#include "Raven/Platform/Input.hpp"

namespace Raven
{
	Key TranslateXcbKeycode(xcb_keycode_t keycode);
}
