#include "Core/UiProbe.hpp"

#include "Editor/EditorStyle.hpp"
#include "UI/UiContext.hpp"

#include <format>

namespace Raven
{
	namespace
	{
		constexpr std::size_t ListRows = 10'000;
	}

	void DrawUiProbe(UI::UiContext& ui, UiProbe& probe)
	{
		ui.SetRightToLeft(probe.RightToLeft);
		const auto& look = GetEditorLook();
		const auto kept = [&probe](const UI::Interaction& result, std::string text)
		{
			if (result.Committed)
			{
				probe.Kept = std::move(text);
				++probe.Commits;
			}
		};
		UI::Style screen = EditorStyle(EditorRole::Panel);
		screen.Absolute = true;
		screen.Start = 24.0f;
		screen.Top = 24.0f;
		screen.Bottom = 24.0f;
		screen.Width = 1180.0f;
		screen.Direction = UI::Flow::Row;
		screen.Gap = 16.0f;
		ui.Begin("UiProbe", screen);

		// The first column: text fields, value widgets, a pop-up menu and a scroll box.
		UI::Style column;
		column.Gap = look.Gap;
		column.Width = 600.0f;
		ui.Begin("Widgets", column);
		ui.Text("Title", "Widget test screen", EditorStyle(EditorRole::Title));
		ui.Text("Help", "Click or Tab into a field; Korean and other languages type through the IME. Drag a number "
			"sideways (Shift fine, Ctrl stepped) or click it to type. The wheel scrolls the box under the pointer.",
			EditorStyle(EditorRole::Note));
		UI::Style row = EditorStyle(EditorRole::Row);
		row.Padding = {};
		UI::Style label = EditorStyle(EditorRole::Label);
		label.Width = 150.0f;
		UI::Style control;
		control.Grow = 1.0f;
		const auto styled = [&control](EditorRole role)
		{
			UI::Style style = EditorStyle(role);
			style.Grow = control.Grow;
			return style;
		};
		static constexpr const char* Labels[] = { "Latin", "Korean", "Arabic and Latin", "Empty" };
		for (std::size_t index = 0; index < probe.Fields.size(); ++index)
		{
			ui.BeginKey("Field", index + 1, row);
			ui.Text("Label", Labels[index], label);
			const auto result = ui.TextField("Value", probe.Fields[index], styled(EditorRole::Field));
			kept(result, std::format("{}: {}", Labels[index], probe.Fields[index]));
			ui.End();
		}
		ui.Begin("Distance", row);
		ui.Text("Label", "Distance", label);
		const auto distance = ui.DragNumber("Value", probe.Distance, { 0.0, 1'000.0, 0.5, 0.05, 2, "m" },
			styled(EditorRole::Number));
		kept(distance, std::format("Distance: {:.2f} m", probe.Distance));
		ui.End();
		ui.Begin("Temperature", row);
		ui.Text("Label", "Colour temperature", label);
		const auto temperature = ui.DragNumber("Value", probe.Temperature, { 1'000.0, 20'000.0, 100.0, 0.0, 0, "K" },
			styled(EditorRole::Number));
		kept(temperature, std::format("Colour temperature: {:.0f} K", probe.Temperature));
		ui.End();
		ui.Begin("Illuminance", row);
		ui.Text("Label", "Sun illuminance", label);
		const auto illuminance = ui.Slider("Value", probe.Illuminance, { 0.0, 150'000.0, 1'000.0, 0.0, 0, "lx" },
			styled(EditorRole::Slider));
		kept(illuminance, std::format("Sun illuminance: {:.0f} lx", probe.Illuminance));
		ui.End();
		ui.Begin("Quality", row);
		ui.Text("Label", "Quality", label);
		static constexpr std::string_view Qualities[] = { "Low", "Medium", "High" };
		const auto quality = ui.Dropdown("Value", probe.Quality, Qualities, styled(EditorRole::Dropdown));
		kept(quality, std::format("Quality: {}", Qualities[probe.Quality]));
		ui.End();
		ui.Begin("Switches", row);
		ui.Text("Label", "Switches", label);
		const auto shadows = ui.Toggle("Shadows", "Shadows", probe.Shadows, EditorStyle(EditorRole::Toggle));
		kept(shadows, std::format("Shadows: {}", probe.Shadows ? "on" : "off"));
		const auto direction = ui.Toggle("Direction", "Right-to-left screen", probe.RightToLeft, EditorStyle(EditorRole::Toggle));
		kept(direction, std::format("Right-to-left: {}", probe.RightToLeft ? "on" : "off"));
		ui.End();
		ui.Begin("Menu", row);
		ui.Text("Label", "Pop-up", label);
		if (ui.Button("Open", "Actions...", EditorStyle(EditorRole::Button)).Clicked)
			ui.OpenPopup("Actions");
		if (ui.BeginPopup("Actions", EditorStyle(EditorRole::Popup)))
		{
			static constexpr const char* Actions[] = { "Duplicate", "Rename", "Delete" };
			for (std::size_t index = 0; index < std::size(Actions); ++index)
			{
				UI::Style item = EditorStyle(EditorRole::Button);
				item.Background.A = 0.0f;
				item.BorderWidth = 0.0f;
				item.TextAlign = UI::TextAlignment::Start;
				item.MinWidth = 160.0f;
				ui.BeginKey("Action", index + 1, {});
				if (ui.Button("Item", Actions[index], item).Clicked)
				{
					probe.Kept = std::format("Menu: {}", Actions[index]);
					++probe.Commits;
					ui.ClosePopup();
				}
				ui.End();
			}
			ui.End();
		}
		ui.End();
		ui.Text("Kept", probe.Kept.empty() ? std::string("A kept value (one undo step) is shown here") :
			std::format("Kept ({}): {}", probe.Commits, probe.Kept), EditorStyle(EditorRole::Note));
		UI::Style box = EditorStyle(EditorRole::List);
		box.Grow = 1.0f;
		box.MinHeight = 80.0f;
		box.Padding = UI::All(look.ControlPadding * 1.5f);
		box.Gap = 4.0f;
		ui.BeginScroll("Notes", box);
		for (std::size_t index = 0; index < 40; ++index)
		{
			ui.BeginKey("Note", index + 1, {});
			ui.Text("Text", std::format("Scroll box line {}: children keep their natural size and are clipped to the box.",
				index + 1), EditorStyle(EditorRole::Note));
			ui.End();
		}
		ui.End();
		ui.End();

		// The second column: a virtualized list of ten thousand rows, only the ones in view declared.
		UI::Style side;
		side.Gap = look.Gap;
		side.Grow = 1.0f;
		ui.Begin("ListColumn", side);
		ui.Text("Title", std::format("{} rows, row {} selected", ListRows, probe.Selected), EditorStyle(EditorRole::Title));
		UI::Style list = EditorStyle(EditorRole::List);
		list.Grow = 1.0f;
		list.Padding = UI::All(2.0f);
		const auto range = ui.BeginList("Rows", ListRows, look.RowHeight, list);
		UI::Style rowStyle = EditorStyle(EditorRole::Row);
		UI::Style name = EditorStyle(EditorRole::Button);
		name.Background.A = 0.0f;
		name.BorderWidth = 0.0f;
		name.Padding = UI::Symmetric(4.0f, 0.0f);
		name.TextAlign = UI::TextAlignment::Start;
		name.Grow = 1.0f;
		name.Align = UI::Place::Stretch;
		UI::Style value = EditorStyle(EditorRole::Note);
		value.Wrap = false;
		value.Width = 90.0f;
		value.TextAlign = UI::TextAlignment::End;
		for (auto index = range.First; index < range.End; ++index)
		{
			rowStyle.Background = index == probe.Selected ? look.Accent : UI::Color{ 0.0f, 0.0f, 0.0f, 0.0f };
			rowStyle.Background.A = index == probe.Selected ? 0.35f : index % 2 == 0 ? 0.0f : 0.04f;
			if (index % 2 == 1 && index != probe.Selected)
				rowStyle.Background = UI::Color{ 1.0f, 1.0f, 1.0f, 0.04f };
			ui.BeginRow(index, rowStyle);
			if (ui.Button("Name", std::format("Entity {:05}", index), name).Clicked)
				probe.Selected = index;
			ui.Text("Value", std::format("{:.2f} m", static_cast<double>(index) * 0.25), value);
			ui.End();
		}
		ui.End();
		ui.End();
		ui.End();
	}
}
