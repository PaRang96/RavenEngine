#pragma once

#include "Raven/Platform/Input.hpp"
#include "Text/TextSystem.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace Raven::UI
{
	// How a snapshot ended an edit: Enter keeps the value, Esc restores the one the field had on focus.
	enum class TextEditEnd : std::uint8_t { None, Keep, Restore };

	// The part of a snapshot that belongs to one field. When focus moves between fields within a snapshot (a click or
	// Tab), the keys and text before the move belong to the field that had focus, and the rest to the new one.
	struct TextEditSpan
	{
		// The events [First, End); text typed before event End still belongs to the span.
		std::size_t First = 0;
		std::size_t End = static_cast<std::size_t>(-1);
		// Whether the snapshot's composition is this field's: a field that has just taken focus leaves it to the one
		// that lost it.
		bool Composition = true;
	};

	// The editing state of the focused one-line text field (docs/UIDesign.md, "TextField"; docs/EditorDesign.md, F3):
	// the value, the caret and the selection's other end as UTF-8 offsets on grapheme boundaries, and the horizontal
	// scroll that keeps the caret in view. Keys and typed text apply in the order they were typed; the caret moves by
	// where stops are drawn, so the arrows move visually through mixed-direction text, and Ctrl moves by words.
	// Tab and focus are the UI context's.
	class TextEditor
	{
	public:
		// Lays a value out as the field draws it (one line, trailing spaces kept).
		using LayoutText = std::function<const Text::TextBlock&(std::string_view)>;

		TextEditor(Text::TextSystem& text, std::string value);

		const std::string& GetValue() const noexcept { return m_Value; }
		const std::string& GetOriginal() const noexcept { return m_Original; }
		std::uint32_t GetCaret() const noexcept { return m_Caret; }
		std::uint32_t GetAnchor() const noexcept { return m_Anchor; }
		bool HasSelection() const noexcept { return m_Caret != m_Anchor; }

		// The value changed from outside while focused (a game wrote it): the caret stays where it can.
		void Sync(std::string_view value);
		// Applies the snapshot's keys and typed text. `rightToLeft` is the field's paragraph direction, which swaps the
		// direction of word moves. A composition in progress first replaces the selection.
		TextEditEnd Apply(const InputState& input, const LayoutText& layout, bool rightToLeft, const TextEditSpan& span = {});
		// Keeps the composition the field showed when it lost focus, as if typed; the window drops the IME's copy.
		void Commit(std::string_view composition) { Insert(composition); }
		// A press at a caret stop; `extend` (Shift) keeps the selection's other end.
		void Place(std::uint32_t offset, bool extend);
		void SelectAll();

		// The value as shown: the composition inserted at the caret. Sets where it sits and where the caret is drawn.
		std::string Display(const TextComposition& composition, std::uint32_t& compositionStart,
			std::uint32_t& displayCaret) const;

		// Horizontal scroll in logical pixels; the field keeps it so the caret stays in view.
		float Scroll = 0.0f;

	private:
		void Insert(std::string_view text);
		void Erase(std::uint32_t from, std::uint32_t to);
		bool DeleteSelection();
		std::uint32_t Stop(const Text::TextBlock& block, std::uint32_t offset, int direction) const;
		TextEditEnd Key(const InputEvent& event, const LayoutText& layout, bool rightToLeft);

		Text::TextSystem& m_Text;
		std::string m_Value;
		std::string m_Original;
		std::uint32_t m_Caret = 0;
		std::uint32_t m_Anchor = 0;
	};
}
