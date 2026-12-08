// The value widgets of UiContext (docs/EditorDesign.md, section 3.4): text fields, numbers dragged or typed, sliders
// and dropdowns. Layout, layers, scrolling and drawing are in UiContext.cpp.
#include "UI/UiContext.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace Raven::UI
{
	namespace
	{
		// A DragNumber drags once the pointer moves this far; less is a click, which types.
		constexpr float DragThreshold = 3.0f;
		// A dropdown's list scrolls past this height.
		constexpr float DropdownHeight = 320.0f;

		// The default drag speed: a three-hundredth of a finite range, else ten of the last shown digit.
		double DragSpeed(const NumberFormat& format) noexcept
		{
			if (format.Speed > 0.0)
				return format.Speed;
			if (std::isfinite(format.Min) && std::isfinite(format.Max) && format.Max > format.Min)
				return (format.Max - format.Min) / 300.0;
			return std::pow(10.0, -std::clamp(format.Decimals, 0, 12)) * 10.0;
		}

		// Inside the range and rounded to the shown digits, so a drag never leaves noise such as 0.30000001.
		double Limit(double value, const NumberFormat& format) noexcept
		{
			if (format.Max >= format.Min)
				value = std::clamp(value, format.Min, format.Max);
			const double unit = std::pow(10.0, std::clamp(format.Decimals, 0, 12));
			const double rounded = std::round(value * unit) / unit;
			return (std::isfinite(rounded) ? rounded : value) + 0.0;
		}

		std::string FormatNumber(double value, const NumberFormat& format)
		{
			return std::format("{:.{}f}", value + 0.0, std::clamp(format.Decimals, 0, 12));
		}

		std::string ShowNumber(double value, const NumberFormat& format)
		{
			auto text = FormatNumber(value, format);
			if (!format.Unit.empty())
			{
				text += ' ';
				text += format.Unit;
			}
			return text;
		}

		// A typed number; the unit may follow it. False when the text is not a number.
		bool ParseNumber(std::string_view text, const NumberFormat& format, double& value)
		{
			const auto trim = [&text]
			{
				while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
					text.remove_prefix(1);
				while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
					text.remove_suffix(1);
			};
			trim();
			if (!format.Unit.empty() && text.ends_with(format.Unit))
			{
				text.remove_suffix(format.Unit.size());
				trim();
			}
			if (!text.empty() && text.front() == '+')
				text.remove_prefix(1);
			double parsed = 0.0;
			const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
			if (text.empty() || result.ec != std::errc{} || result.ptr != text.data() + text.size() || !std::isfinite(parsed))
				return false;
			value = parsed;
			return true;
		}

		bool Ranged(const NumberFormat& format) noexcept
		{
			return std::isfinite(format.Min) && std::isfinite(format.Max) && format.Max > format.Min;
		}
	}

	UiContext::FieldEnd UiContext::EditText(std::uint64_t key, std::uint32_t index, std::string& value, const Style& style,
		Interaction& result)
	{
		// A typed number reads left to right on a mirrored screen too.
		const bool number = m_Elements[index].Kind == ElementKind::DragNumber;
		const bool rightToLeft = m_RightToLeft && !number;
		const auto fieldStyle = FieldStyleOf(style, number);
		const auto layout = [this, &fieldStyle](std::string_view text) -> const Text::TextBlock&
		{
			return m_Text.Layout(text, fieldStyle);
		};
		if (m_Focused != key || !m_Input)
		{
			auto end = FieldEnd::Idle;
			// Focus moved on this frame: the keys and text typed before the move, and the composition shown, stay.
			if (m_Leaving == key && m_LeavingEdit && m_Input)
			{
				auto& edit = *m_LeavingEdit;
				edit.Sync(value);
				const auto before = edit.GetValue();
				const auto stop = m_HandoffByEvent ? edit.Apply(*m_Input, layout, rightToLeft, { 0, m_Handoff, true })
					: TextEditEnd::None;
				if (stop == TextEditEnd::None && m_Input->Composition.IsActive())
					edit.Commit(m_Input->Composition.Text);
				value = edit.GetValue();
				result.Changed = value != before;
				end = stop == TextEditEnd::Restore ? FieldEnd::Restored : stop == TextEditEnd::Keep ? FieldEnd::Kept : FieldEnd::Left;
				result.Committed = end != FieldEnd::Restored && value != edit.GetOriginal();
				m_LeavingEdit.reset();
			}
			if (m_EditId == key)
			{
				m_Edit.reset();
				m_EditId = 0;
			}
			return end;
		}
		const auto now = std::chrono::steady_clock::now();
		if (!m_Edit || m_EditId != key)
		{
			m_Edit.emplace(m_Text, value);
			m_EditId = key;
			m_BlinkStart = now;
		}
		else
			m_Edit->Sync(value);
		auto& edit = *m_Edit;
		const auto caret = edit.GetCaret();
		const auto anchor = edit.GetAnchor();
		const auto before = edit.GetValue();
		const auto& input = *m_Input;
		// Taking focus from another field this frame: only the events after the move are this field's, and the
		// composition is the other field's.
		const TextEditSpan span{ m_Leaving != 0 && m_HandoffByEvent ? m_Handoff + 1 : 0, static_cast<std::size_t>(-1),
			m_Leaving == 0 };
		static const TextComposition none{};
		const auto& composition = span.Composition ? input.Composition : none;
		// The pointer: a press places the caret (Shift extends), a drag extends, by last frame's text position.
		const auto entry = m_Cache.find(key);
		const auto left = input.GetMouseButtonState(MouseButton::Left);
		if (entry != m_Cache.end() && input.HasCursorPosition && !composition.IsActive() &&
			((left.Pressed && m_Hovered == key) || (left.Down && !left.Pressed && m_Active == key)))
		{
			const auto offset = Text::OffsetAt(layout(edit.GetValue()), (m_CursorX - entry->second.TextX) * m_Scale,
				(m_CursorY - entry->second.TextY) * m_Scale);
			edit.Place(offset, !left.Pressed || (input.GetModifiers() & Modifier::Shift) != Modifier::None);
		}
		const auto end = edit.Apply(input, layout, rightToLeft, span);
		value = edit.GetValue();
		result.Changed = value != before;
		if (end != TextEditEnd::None)
		{
			const bool kept = end == TextEditEnd::Keep;
			result.Committed = kept && value != edit.GetOriginal();
			result.Focused = false;
			m_Focused = 0;
			m_Edit.reset();
			m_EditId = 0;
			return kept ? FieldEnd::Kept : FieldEnd::Restored;
		}
		if (edit.GetCaret() != caret || edit.GetAnchor() != anchor || result.Changed || !input.Typed.empty())
			m_BlinkStart = now;
		auto& element = m_Elements[index];
		std::uint32_t compositionStart = 0;
		std::uint32_t displayCaret = 0;
		element.Content = edit.Display(composition, compositionStart, displayCaret);
		element.Editing = true;
		element.Caret = displayCaret;
		element.Anchor = composition.IsActive() ? displayCaret : edit.GetAnchor();
		element.CompositionStart = compositionStart;
		element.CompositionEnd = compositionStart + static_cast<std::uint32_t>(composition.Text.size());
		element.TargetStart = compositionStart + composition.TargetStart;
		element.TargetEnd = compositionStart + composition.TargetEnd;
		return FieldEnd::Editing;
	}

	Interaction UiContext::TextField(std::string_view id, std::string& value, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::TextField, style, {});
		auto result = Interact(key);
		const auto end = EditText(key, index, value, style, result);
		if (end == FieldEnd::Kept)
			result.Clicked = true;
		if (end != FieldEnd::Editing)
			m_Elements[index].Content = value;
		m_Elements[index].State = result;
		return result;
	}

	Interaction UiContext::DragNumber(std::string_view id, double& value, const NumberFormat& format, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::DragNumber, style, {});
		auto result = Interact(key);
		if (m_Typing == key)
		{
			// Typing: the text field's editing on the number's text, parsed when Enter is pressed or focus leaves.
			std::string typed = m_Edit && m_EditId == key ? m_Edit->GetValue() :
				m_LeavingEdit && m_Leaving == key ? m_LeavingEdit->GetValue() : FormatNumber(value, format);
			const auto end = EditText(key, index, typed, style, result);
			result.Changed = result.Committed = false;
			if (end == FieldEnd::Editing)
			{
				m_Elements[index].State = result;
				return result;
			}
			m_Typing = 0;
			double parsed = 0.0;
			if (end != FieldEnd::Restored && ParseNumber(typed, format, parsed))
			{
				parsed = Limit(parsed, format);
				if (parsed != value)
				{
					value = parsed;
					result.Changed = result.Committed = true;
				}
			}
		}
		else if (m_Input)
		{
			const auto left = m_Input->GetMouseButtonState(MouseButton::Left);
			if (m_Active == key && left.Pressed)
				m_ValueEdit = { key, value, value, m_CursorX, m_CursorX, false, false };
			// Held, or released this frame: the release's position counts, as the last motion often arrives with it.
			else if (((m_Active == key && left.Down) || m_Released == key) && m_ValueEdit.Id == key)
			{
				if (!m_ValueEdit.Moved && std::abs(m_CursorX - m_ValueEdit.PressX) >= DragThreshold)
				{
					m_ValueEdit.Moved = true;
					m_ValueEdit.LastX = m_CursorX;
				}
				if (m_ValueEdit.Moved)
				{
					// Toward the end edge raises the value; Shift drags a tenth as fast, Ctrl snaps to the step.
					const float delta = (m_CursorX - m_ValueEdit.LastX) * (m_RightToLeft ? -1.0f : 1.0f);
					m_ValueEdit.LastX = m_CursorX;
					const auto modifiers = m_Input->GetModifiers();
					double speed = DragSpeed(format);
					if ((modifiers & Modifier::Shift) != Modifier::None)
						speed *= 0.1;
					m_ValueEdit.Dragged += static_cast<double>(delta) * speed;
					if (format.Max >= format.Min)
						m_ValueEdit.Dragged = std::clamp(m_ValueEdit.Dragged, format.Min, format.Max);
					double next = m_ValueEdit.Dragged;
					if ((modifiers & Modifier::Control) != Modifier::None && format.Step > 0.0)
						next = std::round(next / format.Step) * format.Step;
					next = Limit(next, format);
					if (next != value)
					{
						value = next;
						result.Changed = m_ValueEdit.Changed = true;
					}
				}
			}
			const bool dragged = m_ValueEdit.Id == key && m_ValueEdit.Moved;
			if (m_Released == key && m_ValueEdit.Id == key)
			{
				result.Committed = dragged && m_ValueEdit.Changed && value != m_ValueEdit.Start;
				m_ValueEdit = {};
			}
			// A click without a drag, or Enter, types the number.
			if (result.Clicked && !dragged)
			{
				m_Typing = key;
				m_Focused = key;
				m_Edit.emplace(m_Text, FormatNumber(value, format));
				m_EditId = key;
				m_BlinkStart = std::chrono::steady_clock::now();
				auto& element = m_Elements[index];
				element.Content = m_Edit->GetValue();
				element.Editing = true;
				element.Caret = m_Edit->GetCaret();
				element.Anchor = m_Edit->GetAnchor();
				result.Focused = true;
				element.State = result;
				return result;
			}
		}
		m_Elements[index].Content = ShowNumber(value, format);
		m_Elements[index].State = result;
		return result;
	}

	Interaction UiContext::Slider(std::string_view id, double& value, const NumberFormat& format, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::Slider, style, {});
		auto result = Interact(key);
		const bool ranged = Ranged(format);
		const auto set = [&](double next)
		{
			if (ranged && format.Step > 0.0)
				next = format.Min + std::round((next - format.Min) / format.Step) * format.Step;
			next = Limit(next, format);
			if (next == value)
				return false;
			value = next;
			result.Changed = true;
			return true;
		};
		if (m_Input && ranged)
		{
			// The pointer sets the value where it is along the bar, from the start edge.
			const auto left = m_Input->GetMouseButtonState(MouseButton::Left);
			const auto entry = m_Cache.find(key);
			if (m_Active == key && left.Pressed)
				m_ValueEdit = { key, value, value, m_CursorX, m_CursorX, true, false };
			if (((m_Active == key && left.Down) || m_Released == key) && m_ValueEdit.Id == key && entry != m_Cache.end() &&
				entry->second.Width > 0.0f)
			{
				float fraction = std::clamp((m_CursorX - entry->second.X) / entry->second.Width, 0.0f, 1.0f);
				if (m_RightToLeft)
					fraction = 1.0f - fraction;
				if (set(format.Min + (format.Max - format.Min) * fraction))
					m_ValueEdit.Changed = true;
			}
			if (m_Released == key && m_ValueEdit.Id == key)
			{
				result.Committed = m_ValueEdit.Changed && value != m_ValueEdit.Start;
				m_ValueEdit = {};
			}
			// While focused the arrows along the bar step it, each press one change.
			if (m_Focused == key)
				for (const auto& event : m_Input->Events)
				{
					if (event.Code.Device != InputDevice::Keyboard || event.Transition == InputTransition::Released)
						continue;
					const auto pressed = event.Code.GetKey();
					const double step = format.Step > 0.0 ? format.Step : (format.Max - format.Min) / 100.0;
					double next = value;
					if (pressed == Key::Right || pressed == Key::Left)
						next += ((pressed == Key::Right) != m_RightToLeft ? step : -step);
					else if (pressed == Key::Home)
						next = format.Min;
					else if (pressed == Key::End)
						next = format.Max;
					else
						continue;
					if (set(next))
						result.Committed = true;
				}
		}
		auto& element = m_Elements[index];
		element.Fraction = ranged ? static_cast<float>((value - format.Min) / (format.Max - format.Min)) : 0.0f;
		element.Content = ShowNumber(value, format);
		element.State = result;
		return result;
	}

	Interaction UiContext::Dropdown(std::string_view id, std::size_t& selected, std::span<const std::string_view> choices,
		const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::Dropdown, style,
			selected < choices.size() ? Shown(choices[selected]) : std::string{});
		auto result = Interact(key);
		m_Elements[index].State = result;
		const auto popup = (key ^ 0x2545F4914F6CDD1Dull) * 1099511628211ull;
		const bool open = std::any_of(m_Popups.begin(), m_Popups.end(), [popup](const Popup& p) { return p.Id == popup; });
		bool focusChoice = false;
		if (result.Clicked && !open)
		{
			OpenPopupAt(popup);
			// Opened from the keyboard: the current choice takes focus, so the arrows and Enter pick.
			focusChoice = !m_Input || !m_Input->GetMouseButtonState(MouseButton::Left).Released;
		}
		const auto found = m_Cache.find(key);
		Style list;
		list.MinWidth = found != m_Cache.end() ? found->second.Width : Auto;
		list.Padding = All(4.0f);
		list.Background = style.Background;
		list.Background.A = 1.0f;
		list.BorderColor = style.BorderColor;
		list.BorderWidth = std::max(1.0f, style.BorderWidth);
		list.CornerRadius = style.CornerRadius;
		if (!BeginPopupAt(popup, list))
			return result;
		Style scroll;
		scroll.MaxHeight = DropdownHeight;
		scroll.AccentColor = style.AccentColor;
		BeginScrollArea(MakeId("Choices"), ElementKind::Scroll, ElementKind::ScrollContent, scroll, Auto);
		for (std::size_t choice = 0; choice < choices.size(); ++choice)
		{
			Style item;
			item.Padding = Symmetric(8.0f, 4.0f);
			item.FontSize = style.FontSize;
			item.TextColor = style.TextColor;
			item.CornerRadius = 3.0f;
			item.Wrap = false;
			if (choice == selected)
			{
				item.Background = style.AccentColor;
				item.Background.A *= 0.35f;
			}
			const auto choiceKey = MakeId("Choice", static_cast<std::uint64_t>(choice) + 1);
			const auto choiceIndex = Add(choiceKey, ElementKind::Button, item, Shown(choices[choice]));
			const auto picked = Interact(choiceKey);
			m_Elements[choiceIndex].State = picked;
			if (focusChoice && choice == selected)
				m_FocusRequest = choiceKey;
			if (picked.Clicked)
			{
				if (selected != choice)
				{
					selected = choice;
					result.Changed = result.Committed = true;
				}
				// Picked from the keyboard, focus returns to the dropdown.
				if (m_Focused == choiceKey)
					m_FocusRequest = key;
				ClosePopup();
			}
		}
		End();
		End();
		return result;
	}
}
