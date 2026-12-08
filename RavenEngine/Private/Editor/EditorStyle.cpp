#include "Editor/EditorStyle.hpp"

#include <array>
#include <cstddef>

namespace Raven
{
	namespace
	{
		std::array<UI::Style, static_cast<std::size_t>(EditorRole::Count)> BuildStyles(const EditorLook& look)
		{
			std::array<UI::Style, static_cast<std::size_t>(EditorRole::Count)> styles{};
			const auto at = [&styles](EditorRole role) -> UI::Style& { return styles[static_cast<std::size_t>(role)]; };
			for (auto& style : styles)
			{
				style.FontSize = look.FontSize;
				style.TextColor = look.Text;
				style.AccentColor = look.Accent;
			}
			auto& panel = at(EditorRole::Panel);
			panel.Padding = UI::All(look.Padding);
			panel.Gap = look.Gap;
			panel.Background = look.Panel;
			panel.CornerRadius = look.CornerRadius * 1.5f;
			at(EditorRole::Title).FontSize = look.TitleSize;
			auto& label = at(EditorRole::Label);
			label.Wrap = false;
			label.Shrink = 0.0f;
			auto& note = at(EditorRole::Note);
			note.FontSize = look.NoteSize;
			note.TextColor = look.MutedText;
			// Controls: a filled box with a thin border, one line of text.
			for (const auto role : { EditorRole::Button, EditorRole::Field, EditorRole::Number, EditorRole::Slider,
				EditorRole::Dropdown })
			{
				auto& control = at(role);
				control.Padding = UI::Symmetric(look.ControlPadding * 1.5f, look.ControlPadding);
				control.Background = role == EditorRole::Field ? look.Surface : look.Control;
				control.BorderColor = look.Border;
				control.BorderWidth = look.BorderWidth;
				control.CornerRadius = look.CornerRadius;
				control.Wrap = false;
			}
			at(EditorRole::Button).TextAlign = UI::TextAlignment::Center;
			at(EditorRole::Toggle).Wrap = false;
			auto& list = at(EditorRole::List);
			list.Background = look.Surface;
			list.BorderColor = look.Border;
			list.BorderWidth = look.BorderWidth;
			list.CornerRadius = look.CornerRadius;
			auto& row = at(EditorRole::Row);
			row.Direction = UI::Flow::Row;
			row.Align = UI::Place::Center;
			row.Gap = look.Gap;
			row.Padding = UI::Symmetric(look.ControlPadding * 1.5f, 0.0f);
			auto& popup = at(EditorRole::Popup);
			popup.Padding = UI::All(look.ControlPadding);
			popup.Background = look.Control;
			popup.Background.A = 1.0f;
			popup.BorderColor = look.Border;
			popup.BorderWidth = look.BorderWidth;
			popup.CornerRadius = look.CornerRadius;
			popup.Gap = 2.0f;
			return styles;
		}
	}

	const EditorLook& GetEditorLook() noexcept
	{
		static const EditorLook look{};
		return look;
	}

	const UI::Style& EditorStyle(EditorRole role) noexcept
	{
		static const auto styles = BuildStyles(GetEditorLook());
		return styles[static_cast<std::size_t>(role)];
	}
}
