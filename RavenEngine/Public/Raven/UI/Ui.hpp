#pragma once

#include "Raven/Assets/AssetRef.hpp"

#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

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

	struct Edges
	{
		float Left = 0.0f;
		float Top = 0.0f;
		float Right = 0.0f;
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

	// Text to show through the game's string tables (docs/UIDesign.md, section 2): a stable key and
	// the values for its {0}, {1}... placeholders. Until string tables exist the key itself is shown,
	// with the arguments filled in, so screens written now need no change when tables arrive.
	struct UiText
	{
		std::string_view Key;
		std::span<const std::string_view> Args{};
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
