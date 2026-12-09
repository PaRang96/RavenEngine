#pragma once

#include "Raven/Assets/AssetRef.hpp"

#include <concepts>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace Raven::UI
{
	// The engine's immediate UI over an engine-owned, ID-keyed cache (docs/UIDesign.md, decision (c)).
	// Game code declares elements every frame in the Control or Update phase; the engine lays them out
	// with Yoga after Update, draws them on the shared 2D path, and returns interactions computed from
	// the previous frame's layout. Nothing the UI keeps points into the game module.
	//
	// IDs: an element's ID is a stable key, hashed with the IDs of the Begin scopes around it. It is
	// never the displayed text, so switching languages keeps focus and state (UIDesign.md section 2).
	// Lists pass a per-item key, such as an EntityRef's value, through BeginKey.
	//
	// Sizes are logical pixels, the unit design tools use; the engine multiplies them by the UI scale
	// (the window's DPI scale times the user's setting) when drawing.

	// sRGB colors with straight alpha, as design tools give them.
	struct Color
	{
		float R = 1.0f;
		float G = 1.0f;
		float B = 1.0f;
		float A = 1.0f;
	};

	constexpr Color Rgba(std::uint32_t rgba) noexcept
	{
		return { static_cast<float>((rgba >> 24) & 0xFF) / 255.0f, static_cast<float>((rgba >> 16) & 0xFF) / 255.0f,
			static_cast<float>((rgba >> 8) & 0xFF) / 255.0f, static_cast<float>(rgba & 0xFF) / 255.0f };
	}

	inline constexpr float Auto = std::numeric_limits<float>::quiet_NaN();

	enum class Flow : std::uint8_t { Column, Row };
	enum class Place : std::uint8_t { Start, Center, End, Stretch, SpaceBetween };
	enum class TextAlignment : std::uint8_t { Start, Center, End };

	// Start and End follow the UI's direction (left and right on a left-to-right screen, swapped on a
	// right-to-left one), so a mirrored screen needs no second layout (docs/UIDesign.md, section 3).
	struct Edges
	{
		float Start = 0.0f;
		float Top = 0.0f;
		float End = 0.0f;
		float Bottom = 0.0f;
	};

	constexpr Edges All(float value) noexcept { return { value, value, value, value }; }
	constexpr Edges Symmetric(float horizontal, float vertical) noexcept { return { horizontal, vertical, horizontal, vertical }; }

	// Layout and look of one element. Flex layout follows CSS (Yoga): Start and End follow the UI's
	// direction, so right-to-left screens mirror without code changes.
	struct Style
	{
		Flow Direction = Flow::Column;
		Place Justify = Place::Start;
		Place Align = Place::Stretch;
		float Gap = 0.0f;
		Edges Padding;
		Edges Margin;
		float Width = Auto;
		float Height = Auto;
		float MinWidth = Auto;
		float MinHeight = Auto;
		float MaxWidth = Auto;
		float MaxHeight = Auto;
		float Grow = 0.0f;
		float Shrink = 1.0f;
		// Absolute elements are placed by their offsets from the parent's edges, like Unreal's canvas
		// panel anchors; Start and End offsets follow the direction.
		bool Absolute = false;
		float Start = Auto;
		float Top = Auto;
		float End = Auto;
		float Bottom = Auto;
		Color Background{ 0.0f, 0.0f, 0.0f, 0.0f };
		Color BorderColor{ 0.0f, 0.0f, 0.0f, 0.0f };
		float BorderWidth = 0.0f;
		float CornerRadius = 0.0f;
		// Text: the em size in logical pixels, as design tools state it.
		float FontSize = 16.0f;
		Color TextColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		// The widgets' marks: a slider's filled part, a list or field selection, a scroll bar's thumb.
		Color AccentColor{ 0.33f, 0.56f, 1.0f, 1.0f };
		TextAlignment TextAlign = TextAlignment::Start;
		// A multiple of FontSize; zero uses the font's own spacing.
		float LineHeight = 0.0f;
		bool Wrap = true;
		// Reserved, not read yet: text always uses the engine's fonts at regular weight. When game fonts land, an
		// empty Font keeps the engine's fonts, which also stay the fallback for scripts a game font lacks, and
		// Weight follows CSS (400 regular, 700 bold).
		AssetRef<FontAsset> Font;
		std::uint16_t Weight = 400;
	};

	// One argument of a UiText: text, or a number. Numbers are shown in the language's own style ("1,234",
	// "1.234", "1 234") and choose plural forms. Text is borrowed for the call, like the key.
	class UiArg
	{
	public:
		enum class Kind : std::uint8_t
		{
			Text,
			Integer,
			Number,
		};

		UiArg(std::string_view text) noexcept : m_Text(text) {}
		UiArg(const char* text) noexcept : m_Text(text) {}
		UiArg(const std::string& text) noexcept : m_Text(text) {}
		template<std::integral T>
			requires (!std::same_as<T, bool> && !std::same_as<T, char> && !std::same_as<T, char8_t> &&
				!std::same_as<T, char16_t> && !std::same_as<T, char32_t> && !std::same_as<T, wchar_t>)
		UiArg(T value) noexcept
		{
			if constexpr (std::is_unsigned_v<T> && sizeof(T) >= sizeof(std::int64_t))
				if (value > static_cast<T>(std::numeric_limits<std::int64_t>::max()))
				{
					m_Kind = Kind::Number;
					m_Number = static_cast<double>(value);
					return;
				}
			m_Kind = Kind::Integer;
			m_Integer = static_cast<std::int64_t>(value);
		}
		UiArg(double value) noexcept : m_Kind(Kind::Number), m_Number(value) {}
		UiArg(float value) noexcept : m_Kind(Kind::Number), m_Number(value) {}
		// A yes/no is text a translator words, not a number: pass the words.
		UiArg(bool) = delete;

		Kind GetKind() const noexcept { return m_Kind; }
		std::string_view GetText() const noexcept { return m_Text; }
		std::int64_t GetInteger() const noexcept { return m_Integer; }
		double GetNumber() const noexcept { return m_Number; }

	private:
		std::string_view m_Text;
		Kind m_Kind = Kind::Text;
		std::int64_t m_Integer = 0;
		double m_Number = 0.0;
	};

	// Text shown through the game's string tables (docs/UIDesign.md, section 2): a stable key and the arguments of its
	// message. A table entry is an ICU MessageFormat message, such as `{0, plural, one {# drone} other {# drones}}`
	// or `Score {0}`; a key no table translates is shown as a message itself, so English keys need no table.
	// Everything is borrowed for the call: `ui.Text("Score", UiText{ "Score {0}", { score } }, style)`. Explicit, so a
	// plain string stays shown text and only a UiText is looked up.
	struct UiText
	{
		explicit UiText(std::string_view key) noexcept : Key(key) {}
		explicit UiText(const char* key) noexcept : Key(key) {}
		explicit UiText(std::string_view key, std::span<const UiArg> args) noexcept : Key(key), Args(args) {}
		explicit UiText(std::string_view key, std::initializer_list<UiArg> args) noexcept
			: Key(key), Args(args.begin(), args.size()) {}

		std::string_view Key;
		std::span<const UiArg> Args{};
	};

	// What happened to an element, from the previous frame's layout.
	struct Interaction
	{
		bool Hovered = false;
		// Held down by the pointer or the keyboard.
		bool Pressed = false;
		// Activated this frame: pointer released over it, or Enter or Space while it has focus.
		bool Clicked = false;
		bool Focused = false;
		// Value widgets: the value changed this frame (a step of a drag, a typed character, a pick).
		bool Changed = false;
		// Value widgets: an edit that changed the value ended this frame (the drag was released, Enter was
		// pressed, focus left, a choice was picked). One drag or one typed edit reports it once, so an
		// editor records it as one undo step.
		bool Committed = false;
	};

	// How a number is dragged, typed and shown.
	struct NumberFormat
	{
		double Min = -std::numeric_limits<double>::infinity();
		double Max = std::numeric_limits<double>::infinity();
		// Ctrl while dragging, and the arrow keys on a focused slider, move in these steps; zero for none.
		double Step = 0.0;
		// Change per logical pixel of drag; zero picks one from the range or the step. Shift drags a tenth as fast.
		double Speed = 0.0;
		int Decimals = 2;
		// Drawn after the value, such as "m" or "lx".
		std::string_view Unit;
	};

	// The rows a virtualized list shows this frame: declare rows First to End - 1 with BeginRow.
	struct ListRange
	{
		std::size_t First = 0;
		std::size_t End = 0;
	};

	class Ui
	{
	public:
		// A container scope. Child IDs are hashed under it.
		virtual void Begin(std::string_view id, const Style& style) = 0;
		// A container keyed by a value, for list items that move (pass an entity's value, an index).
		virtual void BeginKey(std::string_view id, std::uint64_t key, const Style& style) = 0;
		virtual void End() = 0;
		// Text is a value: it is shown, never hashed into the ID.
		virtual void Text(std::string_view id, std::string_view text, const Style& style) = 0;
		virtual Interaction Button(std::string_view id, std::string_view label, const Style& style) = 0;
		// Flips value when clicked.
		virtual Interaction Toggle(std::string_view id, std::string_view label, bool& value, const Style& style) = 0;
		virtual void Image(std::string_view id, AssetRef<TextureAsset> texture, const Style& style) = 0;

		// One line of text the player types (docs/UIDesign.md, section 5): a click or Tab focuses it and selects
		// the value; caret, selection, clipboard and the IME's composition work in any language. Enter keeps the
		// value (Clicked), Esc restores the one it had on focus, Tab moves on, a click elsewhere keeps it. While it
		// has focus the keyboard reaches nothing else.
		virtual Interaction TextField(std::string_view id, std::string& value, const Style& style) = 0;
		// A number dragged sideways or, after a click, typed. Shift drags finely, Ctrl in steps; the unit is
		// drawn after the value.
		virtual Interaction DragNumber(std::string_view id, double& value, const NumberFormat& format, const Style& style) = 0;
		Interaction DragNumber(std::string_view id, float& value, const NumberFormat& format, const Style& style)
		{
			double wide = value;
			const auto result = DragNumber(id, wide, format, style);
			value = static_cast<float>(wide);
			return result;
		}
		// A number between format.Min and format.Max, both finite; the arrow keys step it while it has focus.
		virtual Interaction Slider(std::string_view id, double& value, const NumberFormat& format, const Style& style) = 0;
		Interaction Slider(std::string_view id, float& value, const NumberFormat& format, const Style& style)
		{
			double wide = value;
			const auto result = Slider(id, wide, format, style);
			value = static_cast<float>(wide);
			return result;
		}
		// One of `choices`, picked from a list that opens above everything.
		virtual Interaction Dropdown(std::string_view id, std::size_t& selected, std::span<const std::string_view> choices,
			const Style& style) = 0;

		// A container whose children keep their natural size and scroll inside it, by the wheel or its bar.
		// Close it with End.
		virtual void BeginScroll(std::string_view id, const Style& style) = 0;
		// A scrolling list of `count` rows of one height in which only the rows in view are declared, so a list
		// of ten thousand rows costs what a screenful does. Declare the returned rows with BeginRow and End,
		// then close the list with End.
		virtual ListRange BeginList(std::string_view id, std::size_t count, float rowHeight, const Style& style) = 0;
		virtual void BeginRow(std::size_t index, const Style& style) = 0;

		// Pop-ups (menus, choices, tips) draw above everything and are never clipped by a scroll box. OpenPopup
		// opens one below the element declared just before; BeginPopup is true while it is open, and then its
		// contents follow, closed with End. A click outside or Esc closes it, as does ClosePopup while it is
		// being declared.
		virtual void OpenPopup(std::string_view id) = 0;
		virtual bool BeginPopup(std::string_view id, const Style& style) = 0;
		virtual void ClosePopup() = 0;
		// The shown text of a key in the current language.
		virtual std::string Localize(const UiText& text) const = 0;
		void Text(std::string_view id, const UiText& text, const Style& style) { Text(id, Localize(text), style); }
		Interaction Button(std::string_view id, const UiText& label, const Style& style)
		{
			return Button(id, Localize(label), style);
		}
		Interaction Toggle(std::string_view id, const UiText& label, bool& value, const Style& style)
		{
			return Toggle(id, Localize(label), value, style);
		}
		// Gives keyboard focus to an element declared in this scope, for menus that open focused.
		virtual void Focus(std::string_view id) = 0;
		// True while some element has keyboard focus or the pointer is over an interactive element;
		// that input is withheld from gameplay.
		virtual bool IsCapturingInput() const noexcept = 0;
		virtual bool IsRightToLeft() const noexcept = 0;

	protected:
		~Ui() = default;
	};
}
