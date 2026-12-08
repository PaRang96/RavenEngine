#pragma once

#include <array>
#include <string>

namespace Raven
{
	namespace UI
	{
		class UiContext;
	}

	// The engine's widget test screen (`--ui-probe`; docs/EditorDesign.md, F3 and F4), drawn by the developer UI
	// context. F3 puts text fields on it for typing Latin, Korean through the IME, and Arabic mixed with Latin; F4 adds
	// every other widget.
	struct UiProbe
	{
		std::array<std::string, 4> Fields{ "Raven engine", "\xEB\xA0\x88\xEC\x9D\xB4\xEB\xB8\x90 \xEC\x97\x94\xEC\xA7\x84",
			"\xD9\x85\xD8\xAD\xD8\xB1\xD9\x83 Raven 2026 \xD8\xB1\xD8\xA7\xD9\x81\xD9\x86", "" };
		bool RightToLeft = false;
		std::string Kept;
	};

	void DrawUiProbe(UI::UiContext& ui, UiProbe& probe);
}
