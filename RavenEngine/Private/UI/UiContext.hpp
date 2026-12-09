#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Platform/Input.hpp"
#include "Raven/Platform/Window.hpp"
#include "Raven/Renderer/Overlay.hpp"
#include "Raven/UI/Ui.hpp"
#include "Text/StringTables.hpp"
#include "Text/TextSystem.hpp"
#include "UI/TextEditor.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Raven
{
	class AssetId;
}

namespace Raven::UI
{
	// One UI context: the game HUD today, later each editor panel (docs/UIDesign.md, section 2). It keeps
	// the frame's element list, the ID-keyed state (rectangles, hover, press, focus) and lays elements
	// out with Yoga after Update, then turns them into overlay quads. Host-owned: it survives module
	// reloads, and declaring the same UI after a reload finds the same state.
	class UiContext final : public Ui
	{
	public:
		// Resolves an image's texture to its bindless element; nullopt draws nothing.
		using TextureResolver = std::function<std::optional<std::uint32_t>(const AssetId&)>;

		explicit UiContext(Text::TextSystem& text);
		~UiContext();
		UiContext(const UiContext&) = delete;
		UiContext& operator=(const UiContext&) = delete;

		void SetTextureResolver(TextureResolver resolver) { m_ResolveTexture = std::move(resolver); }
		// Preview switches (UIDesign.md, layer 1): mirrored layout and pseudo-localized text.
		void SetRightToLeft(bool rightToLeft) noexcept { m_RightToLeft = rightToLeft; }
		void SetPseudoLocalized(bool pseudo) noexcept { m_Pseudo = pseudo; }
		// The string tables Localize reads (docs/UIDesign.md); they outlive the context or are replaced first. Without
		// them a key is shown as it is.
		void SetStrings(const Text::StringTables* strings) noexcept { m_Strings = strings; }

		// Before routing: withholds pointer buttons over an interactive element of the previous frame's
		// layout, and Tab, Enter, Space and the arrows while an element has focus, so gameplay never
		// sees input the UI used (the UI's place above gameplay in FD-29's context stack).
		void FilterInput(InputState& input) const;
		// Starts a frame with the unfiltered input. Width and height are the area in framebuffer
		// pixels; scale is the UI scale (DPI scale times the user's setting).
		void BeginFrame(const InputState& raw, float width, float height, float scale);
		// Lays out what was declared and appends its quads. Collects state not declared for two frames.
		// Exported for hosts and tests that compile the session themselves.
		RAVEN_API void EndFrame(std::vector<OverlayQuad>& out);

		// After EndFrame: the caret's rectangle in framebuffer pixels while a text field has focus, for
		// Window::SetTextInput; null otherwise.
		const TextInputArea* GetTextInput() const noexcept { return m_TextArea ? &*m_TextArea : nullptr; }
		// After EndFrame: a field lost focus while the IME was composing and kept what it showed, so the window must
		// drop the IME's copy (Window::CancelComposition) before it reaches the next field.
		bool DropsComposition() const noexcept { return m_DropComposition; }
		// The pointer's look over the last frame's elements.
		CursorShape GetCursorShape() const noexcept;

		// Ui
		void Begin(std::string_view id, const Style& style) override;
		void BeginKey(std::string_view id, std::uint64_t key, const Style& style) override;
		void End() override;
		void Text(std::string_view id, std::string_view text, const Style& style) override;
		Interaction Button(std::string_view id, std::string_view label, const Style& style) override;
		Interaction Toggle(std::string_view id, std::string_view label, bool& value, const Style& style) override;
		void Image(std::string_view id, AssetRef<TextureAsset> texture, const Style& style) override;
		Interaction TextField(std::string_view id, std::string& value, const Style& style) override;
		Interaction DragNumber(std::string_view id, double& value, const NumberFormat& format, const Style& style) override;
		Interaction Slider(std::string_view id, double& value, const NumberFormat& format, const Style& style) override;
		Interaction Dropdown(std::string_view id, std::size_t& selected, std::span<const std::string_view> choices,
			const Style& style) override;
		void BeginScroll(std::string_view id, const Style& style) override;
		ListRange BeginList(std::string_view id, std::size_t count, float rowHeight, const Style& style) override;
		void BeginRow(std::size_t index, const Style& style) override;
		void OpenPopup(std::string_view id) override;
		bool BeginPopup(std::string_view id, const Style& style) override;
		void ClosePopup() override;
		void Focus(std::string_view id) override;
		using Ui::Text;
		using Ui::Button;
		using Ui::Toggle;
		using Ui::DragNumber;
		using Ui::Slider;
		std::string Localize(const UiText& text) const override;
		bool IsCapturingInput() const noexcept override;
		bool IsRightToLeft() const noexcept override { return m_RightToLeft; }

	private:
		enum class ElementKind : std::uint8_t
		{
			Container, Text, Button, Toggle, Image, TextField, DragNumber, Slider, Dropdown,
			// A scroll box or list, and the implicit node inside it that holds the children and moves by the scroll.
			Scroll, ScrollContent, List, ListContent, Row, Popup,
		};
		// Rectangles in logical pixels: left, top, right, bottom.
		using Rect = std::array<float, 4>;

		struct Element
		{
			std::uint64_t Id = 0;
			std::uint32_t Parent = 0xFFFFFFFFu;
			ElementKind Kind = ElementKind::Container;
			// 0 for the screen; pop-ups draw and take the pointer above it, the last opened on top.
			std::uint8_t Layer = 0;
			Style Look;
			std::string Content;
			std::uint32_t Texture = 0;
			bool HasTexture = false;
			bool On = false;
			// Text fields being edited, and numbers being typed: offsets into Content, which shows the composition at
			// the caret.
			bool Editing = false;
			std::uint32_t Caret = 0;
			std::uint32_t Anchor = 0;
			std::uint32_t CompositionStart = 0;
			std::uint32_t CompositionEnd = 0;
			std::uint32_t TargetStart = 0;
			std::uint32_t TargetEnd = 0;
			// Sliders: the filled part, 0 to 1. Scroll boxes and lists: the scroll this frame. Pop-ups: the anchor's
			// top and bottom, to open above it when there is no room below.
			float Fraction = 0.0f;
			float Scroll = 0.0f;
			float AnchorTop = 0.0f, AnchorBottom = 0.0f;
			Interaction State;
			// Laid out this frame, in logical pixels from the root's top-left, and the clip it draws and is hit inside.
			float X = 0.0f, Y = 0.0f, Width = 0.0f, Height = 0.0f;
			Rect Clip{};
		};

		// What an element keeps between frames, by ID.
		struct Entry
		{
			float X = 0.0f, Y = 0.0f, Width = 0.0f, Height = 0.0f;
			std::uint64_t LastFrame = 0;
			// Text fields: where their text was drawn, in logical pixels, to place the caret under the pointer.
			float TextX = 0.0f, TextY = 0.0f;
			// Scroll boxes and lists: the scroll, and last frame's visible and content heights.
			float Scroll = 0.0f;
			float View = 0.0f;
			float Content = 0.0f;
		};

		// Last frame's elements that take the pointer, in declaration order, for hover, wheel and filtering.
		struct Target
		{
			std::uint64_t Id = 0;
			Rect Box{};
			std::uint8_t Layer = 0;
			// Takes clicks and keyboard focus (widgets); otherwise only the wheel and its bar (scroll boxes).
			bool Interactive = false;
			bool Scrolls = false;
			// A DragNumber not being typed into: the pointer shows it drags sideways.
			bool Drags = false;
		};

		// An open pop-up: its ID and the rectangle it opens next to.
		struct Popup
		{
			std::uint64_t Id = 0;
			Rect Anchor{};
			std::uint64_t Declared = 0;
		};

		// How a text edit ended this frame.
		enum class FieldEnd : std::uint8_t { Idle, Editing, Kept, Restored, Left };

		std::uint64_t MakeId(std::string_view id, std::uint64_t key = 0) const noexcept;
		std::uint32_t Add(std::uint64_t id, ElementKind kind, const Style& style, std::string_view content);
		Interaction Interact(std::uint64_t id);
		std::string Shown(std::string_view text) const;
		Text::TextStyle TextStyleOf(const Element& element, float wrapWidth) const;
		// One line as a field draws it; numbers stay left to right on a mirrored screen, as "42.00 m".
		Text::TextStyle FieldStyleOf(const Style& look, bool number = false) const;
		// The shared text editing of TextField and a typed DragNumber.
		FieldEnd EditText(std::uint64_t key, std::uint32_t index, std::string& value, const Style& style, Interaction& result);
		void BeginScrollArea(std::uint64_t key, ElementKind kind, ElementKind contentKind, const Style& style, float contentHeight);
		void OpenPopupAt(std::uint64_t key);
		bool BeginPopupAt(std::uint64_t key, const Style& style);
		// The pop-up layer pointer input reaches: the top open one, or 0.
		std::uint8_t TopLayer() const noexcept { return static_cast<std::uint8_t>(m_Popups.size()); }
		const Target* HitTarget(float x, float y, bool scrolling) const noexcept;
		void DrawField(const Element& element, float x, float y, float width, float height, const std::array<float, 4>& clip,
			std::vector<OverlayQuad>& out);
		void Layout();
		void Draw(std::vector<OverlayQuad>& out);

		Text::TextSystem& m_Text;
		TextureResolver m_ResolveTexture;
		std::vector<Element> m_Elements;
		std::vector<std::uint32_t> m_Scopes;
		std::unordered_map<std::uint64_t, Entry> m_Cache;
		// Interactive IDs in the previous frame's declaration order, for keyboard navigation, with their layers.
		std::vector<std::uint64_t> m_Order;
		std::vector<std::uint64_t> m_NextOrder;
		std::vector<Target> m_Targets;
		std::uint64_t m_Frame = 0;
		std::uint64_t m_Hovered = 0;
		std::uint64_t m_Active = 0;
		std::uint64_t m_Focused = 0;
		std::uint64_t m_Activated = 0;
		// The element the pointer was released from this frame, which ends a drag.
		std::uint64_t m_Released = 0;
		std::uint64_t m_FocusRequest = 0;
		float m_Width = 0.0f, m_Height = 0.0f, m_Scale = 1.0f;
		float m_CursorX = -1.0f, m_CursorY = -1.0f;
		bool m_RightToLeft = false;
		bool m_Pseudo = false;
		const Text::StringTables* m_Strings = nullptr;
		// The input BeginFrame was given; valid until EndFrame.
		const InputState* m_Input = nullptr;
		// The focused text field's editing state, and the IDs of last frame's text fields (and typed numbers).
		std::optional<TextEditor> m_Edit;
		std::uint64_t m_EditId = 0;
		std::unordered_set<std::uint64_t> m_TextFields;
		// This frame, while focus moves away from the field being edited: that field takes the keys and text before
		// event m_Handoff and keeps the composition, and the newly focused field takes the events after it.
		std::uint64_t m_Leaving = 0;
		std::optional<TextEditor> m_LeavingEdit;
		std::size_t m_Handoff = 0;
		bool m_HandoffByEvent = false;
		bool m_DropComposition = false;
		std::optional<TextInputArea> m_TextArea;
		// The caret shows from this moment, blinking; edits and moves restart it.
		std::chrono::steady_clock::time_point m_BlinkStart{};
		// A value widget held by the pointer: its value when pressed and the drag so far.
		struct ValueEdit
		{
			std::uint64_t Id = 0;
			double Start = 0.0;
			double Dragged = 0.0;
			float LastX = 0.0f;
			float PressX = 0.0f;
			bool Moved = false;
			bool Changed = false;
		} m_ValueEdit;
		// The DragNumber being typed into, through m_Edit.
		std::uint64_t m_Typing = 0;
		// Pop-ups, bottom to top, and the one OpenPopup asked for this frame.
		std::vector<Popup> m_Popups;
		// The scroll box under the pointer that takes the wheel, and the one whose bar is dragged.
		std::uint64_t m_WheelTarget = 0;
		float m_Wheel = 0.0f;
		std::uint64_t m_BarDrag = 0;
		// The bar released this frame: the release's position still moves it, as the last motion often arrives with it.
		std::uint64_t m_BarReleased = 0;
		float m_BarGrab = 0.0f;
	};
}
