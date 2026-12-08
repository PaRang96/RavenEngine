#include "Core/UiProbe.hpp"

#include "UI/UiContext.hpp"

#include <format>

namespace Raven
{
	void DrawUiProbe(UI::UiContext& ui, UiProbe& probe)
	{
		ui.SetRightToLeft(probe.RightToLeft);
		UI::Style panel;
		panel.Absolute = true;
		panel.Start = 24.0f;
		panel.Top = 24.0f;
		panel.Width = 640.0f;
		panel.Padding = UI::All(14.0f);
		panel.Gap = 8.0f;
		panel.Background = UI::Rgba(0x101418F0);
		panel.CornerRadius = 6.0f;
		ui.Begin("UiProbe", panel);
		UI::Style title;
		title.FontSize = 18.0f;
		ui.Text("Title", "UI probe: text fields", title);
		UI::Style note;
		note.FontSize = 13.0f;
		note.TextColor = UI::Rgba(0x9AD0FFFF);
		ui.Text("Help", "Click or Tab into a field. Arrows move by what is drawn, Ctrl by words, Shift selects; Ctrl+A, C, "
			"X, V; Enter keeps, Esc restores. Korean and other languages type through the IME.", note);
		static constexpr const char* Labels[] = { "Latin", "Korean", "Arabic and Latin", "Empty" };
		UI::Style row;
		row.Direction = UI::Flow::Row;
		row.Align = UI::Place::Center;
		row.Gap = 10.0f;
		UI::Style label;
		label.FontSize = 14.0f;
		label.Width = 130.0f;
		label.Wrap = false;
		UI::Style field;
		field.FontSize = 16.0f;
		field.Grow = 1.0f;
		field.Padding = UI::All(6.0f);
		field.Background = UI::Rgba(0x1E252DFF);
		field.BorderColor = UI::Rgba(0x46525EFF);
		field.BorderWidth = 1.0f;
		field.CornerRadius = 4.0f;
		UI::Style value;
		value.FontSize = 12.0f;
		value.TextColor = UI::Rgba(0x8C99A6FF);
		for (std::size_t index = 0; index < probe.Fields.size(); ++index)
		{
			ui.BeginKey("Row", index + 1, row);
			ui.Text("Label", Labels[index], label);
			if (ui.TextField("Field", probe.Fields[index], field).Clicked)
				probe.Kept = std::format("{} kept: {}", Labels[index], probe.Fields[index]);
			ui.End();
		}
		ui.Text("Kept", probe.Kept.empty() ? std::string("Enter keeps a value; it is shown here") : probe.Kept, value);
		UI::Style toggle;
		toggle.FontSize = 14.0f;
		ui.Toggle("Direction", "Right-to-left screen", probe.RightToLeft, toggle);
		ui.End();
	}
}
