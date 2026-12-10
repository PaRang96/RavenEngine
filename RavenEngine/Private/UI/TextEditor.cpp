#include "UI/TextEditor.hpp"

#include "Input/Shortcuts.hpp"
#include "Platform/PlatformClipboard.hpp"

#include <algorithm>
#include <utility>

namespace Raven::UI
{
	namespace
	{
		bool Has(Modifier modifiers, Modifier modifier) noexcept
		{
			return (modifiers & modifier) != Modifier::None;
		}

		// One line: line ends and tabs become spaces, other control characters are dropped.
		std::string OneLine(std::string_view text)
		{
			std::string result;
			result.reserve(text.size());
			for (std::size_t index = 0; index < text.size(); ++index)
			{
				const auto character = static_cast<unsigned char>(text[index]);
				if (character == '\r' && index + 1 < text.size() && text[index + 1] == '\n')
					continue;
				if (character == '\r' || character == '\n' || character == '\t')
					result += ' ';
				else if (character >= 0x20 && character != 0x7F)
					result += static_cast<char>(character);
			}
			return result;
		}

		// The nearest offset at or before `offset` that starts a UTF-8 sequence.
		std::uint32_t SnapToCharacter(const std::string& text, std::uint32_t offset) noexcept
		{
			offset = std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(text.size()));
			while (offset > 0 && offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0) == 0x80)
				--offset;
			return offset;
		}
	}

	TextEditor::TextEditor(Text::TextSystem& text, std::string value)
		: m_Text(text), m_Value(std::move(value)), m_Original(m_Value),
		m_Caret(static_cast<std::uint32_t>(m_Value.size())), m_Anchor(0)
	{
		// Focus selects the whole value, so typing replaces it and the arrows keep it.
	}

	void TextEditor::Sync(std::string_view value)
	{
		if (value == m_Value)
			return;
		m_Value = std::string(value);
		m_Caret = SnapToCharacter(m_Value, m_Caret);
		m_Anchor = SnapToCharacter(m_Value, m_Anchor);
	}

	void TextEditor::Place(std::uint32_t offset, bool extend)
	{
		m_Caret = SnapToCharacter(m_Value, offset);
		if (!extend)
			m_Anchor = m_Caret;
	}

	void TextEditor::SelectAll()
	{
		m_Anchor = 0;
		m_Caret = static_cast<std::uint32_t>(m_Value.size());
	}

	void TextEditor::Insert(std::string_view text)
	{
		const auto line = OneLine(text);
		DeleteSelection();
		m_Value.insert(m_Caret, line);
		m_Caret += static_cast<std::uint32_t>(line.size());
		m_Anchor = m_Caret;
	}

	void TextEditor::Erase(std::uint32_t from, std::uint32_t to)
	{
		if (from > to)
			std::swap(from, to);
		to = std::min<std::uint32_t>(to, static_cast<std::uint32_t>(m_Value.size()));
		if (from < to)
			m_Value.erase(from, to - from);
		m_Caret = m_Anchor = from;
	}

	bool TextEditor::DeleteSelection()
	{
		if (!HasSelection())
			return false;
		Erase(m_Caret, m_Anchor);
		return true;
	}

	std::uint32_t TextEditor::Stop(const Text::TextBlock& block, std::uint32_t offset, int direction) const
	{
		const auto& stops = block.Stops;
		if (direction < 0)
		{
			const auto found = std::lower_bound(stops.begin(), stops.end(), offset);
			return found == stops.begin() ? 0u : *std::prev(found);
		}
		const auto found = std::upper_bound(stops.begin(), stops.end(), offset);
		return found == stops.end() ? static_cast<std::uint32_t>(m_Value.size()) : *found;
	}

	std::string TextEditor::Display(const TextComposition& composition, std::uint32_t& compositionStart,
		std::uint32_t& displayCaret) const
	{
		compositionStart = m_Caret;
		if (!composition.IsActive())
		{
			displayCaret = m_Caret;
			return m_Value;
		}
		displayCaret = m_Caret + std::min<std::uint32_t>(composition.Caret, static_cast<std::uint32_t>(composition.Text.size()));
		std::string shown = m_Value;
		shown.insert(m_Caret, composition.Text);
		return shown;
	}

	TextEditEnd TextEditor::Apply(const InputState& input, const LayoutText& layout, bool rightToLeft, const TextEditSpan& span)
	{
		// The IME replaces the selection with what it composes, as typing does.
		if (span.Composition && input.Composition.IsActive())
			DeleteSelection();
		const auto end = std::min(span.End, input.Events.size());
		std::size_t typed = 0;
		while (typed < input.Typed.size() && input.Typed[typed].Before < span.First)
			++typed;
		for (std::size_t index = span.First; index <= end; ++index)
		{
			for (; typed < input.Typed.size() && input.Typed[typed].Before <= index; ++typed)
				Insert(input.Typed[typed].Text);
			if (index == end)
				break;
			const auto& event = input.Events[index];
			if (event.Code.Device != InputDevice::Keyboard || event.Transition == InputTransition::Released)
				continue;
			if (const auto ended = Key(event, layout, rightToLeft); ended != TextEditEnd::None)
				return ended;
		}
		return TextEditEnd::None;
	}

	TextEditEnd TextEditor::Key(const InputEvent& event, const LayoutText& layout, bool rightToLeft)
	{
		const bool shift = Has(event.Modifiers, Modifier::Shift);
		const bool control = Has(event.Modifiers, Modifier::Control);
		const bool word = Has(event.Modifiers, WordModifier);
		// AltGr arrives as Ctrl+Alt and types characters, so shortcuts need their modifier without Alt.
		const bool shortcut = Has(event.Modifiers, ShortcutModifier) && !Has(event.Modifiers, Modifier::Alt);
		const auto size = static_cast<std::uint32_t>(m_Value.size());
		const auto copy = [this]
		{
			if (HasSelection())
				Platform::SetClipboardText(std::string_view(m_Value).substr(std::min(m_Caret, m_Anchor),
					std::max(m_Caret, m_Anchor) - std::min(m_Caret, m_Anchor)));
		};
		switch (event.Code.GetKey())
		{
		case Key::Left:
		case Key::Right:
		{
			const int direction = event.Code.GetKey() == Key::Left ? -1 : 1;
			if (HasSelection() && !shift)
			{
				// The selection collapses to its edge on the arrow's side.
				const auto& block = layout(m_Value);
				const float caretX = Text::CaretAt(block, m_Caret).X;
				const float anchorX = Text::CaretAt(block, m_Anchor).X;
				m_Caret = m_Anchor = (direction < 0) == (caretX < anchorX) ? m_Caret : m_Anchor;
				break;
			}
			if (word)
				m_Caret = m_Text.WordStop(m_Value, m_Caret, (direction > 0) != rightToLeft);
			else
				m_Caret = Text::MoveVisually(layout(m_Value), m_Caret, direction);
			if (!shift)
				m_Anchor = m_Caret;
			break;
		}
		case Key::Home:
		case Key::End:
			m_Caret = event.Code.GetKey() == Key::Home ? 0u : size;
			if (!shift)
				m_Anchor = m_Caret;
			break;
		case Key::Backspace:
			if (!DeleteSelection())
				Erase(word ? m_Text.WordStop(m_Value, m_Caret, false) : Stop(layout(m_Value), m_Caret, -1), m_Caret);
			break;
		case Key::Delete:
			if (shift && !control && HasSelection())
			{
				copy();
				DeleteSelection();
			}
			else if (!DeleteSelection())
				Erase(m_Caret, word ? m_Text.WordStop(m_Value, m_Caret, true) : Stop(layout(m_Value), m_Caret, 1));
			break;
		case Key::A:
			if (shortcut)
				SelectAll();
			break;
		case Key::C:
			if (shortcut)
				copy();
			break;
		case Key::X:
			if (shortcut)
			{
				copy();
				DeleteSelection();
			}
			break;
		case Key::V:
			if (shortcut)
				Insert(Platform::GetClipboardText());
			break;
		case Key::Insert:
			if (control)
				copy();
			else if (shift)
				Insert(Platform::GetClipboardText());
			break;
		case Key::Enter:
		case Key::NumpadEnter:
			return TextEditEnd::Keep;
		case Key::Escape:
			m_Value = m_Original;
			m_Caret = m_Anchor = static_cast<std::uint32_t>(m_Value.size());
			return TextEditEnd::Restore;
		default:
			break;
		}
		return TextEditEnd::None;
	}
}
