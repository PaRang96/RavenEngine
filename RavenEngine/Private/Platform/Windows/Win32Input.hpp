#pragma once

#include <Windows.h>

#include "Raven/Platform/Input.hpp"

namespace Raven
{
	Key TranslateWin32Key(WPARAM virtualKey, LPARAM keyData);
}
