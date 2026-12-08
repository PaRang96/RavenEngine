#pragma once

#include "Raven/UI/Ui.hpp"

#include <cstdint>

namespace Raven
{
	// What an editor element is, for its look (docs/EditorDesign.md, section 3.4 and T11).
	enum class EditorRole : std::uint8_t
	{
		Panel,
		Title,
		Label,
		Note,
		Button,
		Toggle,
		Field,
		Number,
		Slider,
		Dropdown,
		List,
		Row,
		Popup,
		Count,
	};

	// The editor's interim look: colours, sizes and spacing by role. The design agency's values replace this table's
	// values in M10; widget code asks for a role and never changes for that.
	struct EditorLook
	{
		UI::Color Panel = UI::Rgba(0x15191EF2);
		UI::Color Surface = UI::Rgba(0x1E252DFF);
		UI::Color Control = UI::Rgba(0x2A323CFF);
		UI::Color Border = UI::Rgba(0x46525EFF);
		UI::Color Text = UI::Rgba(0xE6EAEEFF);
		UI::Color MutedText = UI::Rgba(0x8C99A6FF);
		UI::Color Accent = UI::Rgba(0x4F8FF7FF);
		float FontSize = 14.0f;
		float TitleSize = 17.0f;
		float NoteSize = 12.0f;
		float Padding = 12.0f;
		float Gap = 6.0f;
		float ControlPadding = 5.0f;
		float RowHeight = 24.0f;
		float CornerRadius = 4.0f;
		float BorderWidth = 1.0f;
	};

	const EditorLook& GetEditorLook() noexcept;
	// The style of a role, built once from the look.
	const UI::Style& EditorStyle(EditorRole role) noexcept;
}
