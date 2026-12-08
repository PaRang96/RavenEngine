#pragma once

#include <array>
#include <cstddef>
#include <string>

namespace Raven
{
	namespace UI
	{
		class UiContext;
	}

	// The engine's widget test screen (`--ui-probe`; docs/EditorDesign.md, F3 and F4), drawn by the editor's UI
	// context in the editor's interim look: text fields for Latin, Korean through the IME, and Arabic mixed with Latin;
	// every other widget; and a list of ten thousand rows for budget 1.
	struct UiProbe
	{
		std::array<std::string, 4> Fields{ "Raven engine", "\xEB\xA0\x88\xEC\x9D\xB4\xEB\xB8\x90 \xEC\x97\x94\xEC\xA7\x84",
			"\xD9\x85\xD8\xAD\xD8\xB1\xD9\x83 Raven 2026 \xD8\xB1\xD8\xA7\xD9\x81\xD9\x86", "" };
		bool RightToLeft = false;
		bool Shadows = true;
		double Distance = 12.5;
		double Illuminance = 100'000.0;
		double Temperature = 6'500.0;
		std::size_t Quality = 2;
		std::size_t Selected = 0;
		// The last value a widget kept, as an editor would record it as one undo step.
		std::string Kept;
		std::size_t Commits = 0;
	};

	void DrawUiProbe(UI::UiContext& ui, UiProbe& probe);
}
