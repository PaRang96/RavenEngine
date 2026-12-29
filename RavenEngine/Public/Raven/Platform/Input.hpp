#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	// Physical key positions, numbered by USB HID keyboard usage and independent of
	// the keyboard layout. Values are stable across platforms and releases, so saved
	// key bindings may store them.
	enum class Key : std::uint16_t
	{
		Unknown = 0x00,

		A = 0x04, B, C, D, E, F, G, H, I, J, K, L, M,
		N, O, P, Q, R, S, T, U, V, W, X, Y, Z,

		Digit1 = 0x1E, Digit2, Digit3, Digit4, Digit5,
		Digit6, Digit7, Digit8, Digit9, Digit0,

		Enter = 0x28, Escape, Backspace, Tab, Space,
		Minus = 0x2D, Equal, LeftBracket, RightBracket, Backslash,
		NonUSHash = 0x32, Semicolon, Apostrophe, Grave,
		Comma, Period, Slash, CapsLock,

		F1 = 0x3A, F2, F3, F4, F5, F6,
		F7, F8, F9, F10, F11, F12,

		PrintScreen = 0x46, ScrollLock, Pause,
		Insert = 0x49, Home, PageUp, Delete, End, PageDown,
		Right, Left, Down, Up,

		NumLock = 0x53, NumpadDivide, NumpadMultiply,
		NumpadSubtract, NumpadAdd, NumpadEnter,
		Numpad1 = 0x59, Numpad2, Numpad3, Numpad4, Numpad5,
		Numpad6, Numpad7, Numpad8, Numpad9,
		Numpad0, NumpadDecimal,

		NonUSBackslash = 0x64, Application, Power, NumpadEqual,

		F13 = 0x68, F14, F15, F16, F17, F18,
		F19, F20, F21, F22, F23, F24,

		KeypadComma = 0x85, KeypadEqualSign,
		International1 = 0x87, International2, International3,
		International4, International5, International6,
		International7, International8, International9,
		Lang1 = 0x90, Lang2, Lang3, Lang4, Lang5,
		Lang6, Lang7, Lang8, Lang9,

		LeftControl = 0xE0, LeftShift, LeftAlt, LeftSuper,
		RightControl, RightShift, RightAlt, RightSuper
	};

	enum class MouseButton : std::uint8_t
	{
		Left, Right, Middle, X1, X2, Count,
	};

	enum class Modifier : std::uint8_t
	{
		None = 0,
		Shift = 1 << 0,
		Control = 1 << 1,
		Alt = 1 << 2,
		Super = 1 << 3,
	};

	constexpr Modifier operator|(Modifier left, Modifier right)
	{
		return static_cast<Modifier>(
			static_cast<std::uint8_t>(left) |
			static_cast<std::uint8_t>(right));
	}

	struct ButtonState
	{
		bool Down = false;
		bool Pressed = false;
		bool Released = false;
	};

	constexpr Modifier operator&(Modifier left, Modifier right)
	{
		return static_cast<Modifier>(
			static_cast<std::uint8_t>(left) &
			static_cast<std::uint8_t>(right));
	}

	constexpr Modifier operator~(Modifier value)
	{
		return static_cast<Modifier>(~static_cast<std::uint8_t>(value) & 0x0F);
	}

	// The device a physical input belongs to. Gamepads join later without a layout change
	// (docs/GameServicesDesign.md, FD-29).
	enum class InputDevice : std::uint8_t
	{
		Keyboard,
		Mouse,
	};

	// One physical input: a Key or a MouseButton value on its device. Values are stable,
	// so saved bindings may store them.
	struct InputCode
	{
		InputDevice Device = InputDevice::Keyboard;
		std::uint16_t Value = 0;

		static constexpr InputCode FromKey(Key key) noexcept
		{
			return { InputDevice::Keyboard, static_cast<std::uint16_t>(key) };
		}
		static constexpr InputCode FromMouse(MouseButton button) noexcept
		{
			return { InputDevice::Mouse, static_cast<std::uint16_t>(button) };
		}
		constexpr bool IsValid() const noexcept
		{
			if (Device == InputDevice::Keyboard)
				return Value != 0 && Value < 256;
			return Device == InputDevice::Mouse && Value < static_cast<std::uint16_t>(MouseButton::Count);
		}
		constexpr Key GetKey() const noexcept
		{
			return Device == InputDevice::Keyboard ? static_cast<Key>(Value) : Key::Unknown;
		}
		constexpr bool operator==(const InputCode&) const noexcept = default;
	};

	// The modifier a key sets while it is down, or None.
	constexpr Modifier GetModifierOfKey(Key key) noexcept
	{
		switch (key)
		{
		case Key::LeftShift: case Key::RightShift: return Modifier::Shift;
		case Key::LeftControl: case Key::RightControl: return Modifier::Control;
		case Key::LeftAlt: case Key::RightAlt: return Modifier::Alt;
		case Key::LeftSuper: case Key::RightSuper: return Modifier::Super;
		default: return Modifier::None;
		}
	}

	enum class InputTransition : std::uint8_t
	{
		Pressed,
		Released,
		// Native auto-repeat while a key stays down. Pressed fires once per hold.
		Repeated
	};

	// One transition of a key or mouse button, in arrival order across devices.
	struct InputEvent
	{
		InputCode Code{};
		InputTransition Transition = InputTransition::Pressed;
		// Modifiers held after the transition was applied.
		Modifier Modifiers = Modifier::None;
		// Mouse buttons: the pointer position in pixels and the size of the source framebuffer.
		// Zero for keys. A release the platform gives no position for (focus loss, or a backend that
		// reports none) carries the last cursor position and no framebuffer size, so it picks nothing.
		std::int32_t X = 0;
		std::int32_t Y = 0;
		std::uint32_t FramebufferWidth = 0;
		std::uint32_t FramebufferHeight = 0;
	};

	// What a platform backend reports for a mouse-button press.
	struct MouseButtonPress
	{
		MouseButton Button;
		// Button-down or button-up position and size of the source framebuffer in pixels.
		std::int32_t X;
		std::int32_t Y;
		std::uint32_t FramebufferWidth;
		std::uint32_t FramebufferHeight;
	};

	// Text typed this snapshot (docs/EditorDesign.md, section 3.4; T9), kept apart from physical keys: what the
	// keyboard layout or the IME committed, in UTF-8, never control characters (Enter, Tab, Backspace and Esc stay
	// keys). Before is how many of the snapshot's Events came before it, so text fields apply keys and text in the
	// order they were typed.
	struct TypedText
	{
		std::string Text;
		std::uint32_t Before = 0;
	};

	// The IME's text being composed (a Korean syllable, a Japanese phrase before conversion), shown in place by the
	// focused text field and not yet part of its value. Offsets are UTF-8 bytes into Text.
	struct TextComposition
	{
		std::string Text;
		std::uint32_t Caret = 0;
		// The part the IME is converting now, drawn with a thicker underline; empty when none.
		std::uint32_t TargetStart = 0;
		std::uint32_t TargetEnd = 0;

		bool IsActive() const noexcept { return !Text.empty(); }
		bool operator==(const TextComposition&) const = default;
	};

	struct InputState
	{
		static constexpr std::size_t KeyCount = 256;
		static constexpr std::size_t MouseButtonCount =
			static_cast<std::size_t>(MouseButton::Count);

		std::array<ButtonState, KeyCount> Keys{};
		std::array<ButtonState, MouseButtonCount> MouseButtons{};

		// Key and mouse-button transitions in arrival order, including key repeats.
		std::vector<InputEvent> Events{};

		// Whether the window has keyboard focus. Persistent, not cleared per snapshot.
		// Backends that do not report focus leave it true.
		bool Focused = true;

		std::int32_t CursorX = 0;
		std::int32_t CursorY = 0;
		std::int32_t CursorDeltaX = 0;
		std::int32_t CursorDeltaY = 0;
		bool HasCursorPosition = false;

		float ScrollX = 0.0f;
		float ScrollY = 0.0f;

		// Committed text in typing order. Cleared per snapshot.
		std::vector<TypedText> Typed{};
		// The current composition. Persistent, not cleared per snapshot; empty when the IME composes nothing.
		TextComposition Composition{};

		void AddTypedText(std::string_view text)
		{
			const auto before = static_cast<std::uint32_t>(Events.size());
			if (!Typed.empty() && Typed.back().Before == before)
				Typed.back().Text += text;
			else
				Typed.push_back({ std::string(text), before });
		}

		ButtonState GetKeyState(Key key) const
		{
			const auto index = static_cast<std::size_t>(key);
			if (index == 0 || index >= Keys.size())
				return {};
			return Keys[index];
		}

		ButtonState GetMouseButtonState(MouseButton button) const
		{
			const auto index = static_cast<std::size_t>(button);
			if (index >= MouseButtons.size())
				return {};
			return MouseButtons[index];
		}

		bool IsKeyDown(Key key) const
		{
			return GetKeyState(key).Down;
		}

		Modifier GetModifiers() const
		{
			Modifier modifiers = Modifier::None;

			if (IsKeyDown(Key::LeftShift) ||
				IsKeyDown(Key::RightShift))
				modifiers = modifiers | Modifier::Shift;

			if (IsKeyDown(Key::LeftControl) ||
				IsKeyDown(Key::RightControl))
				modifiers = modifiers | Modifier::Control;

			if (IsKeyDown(Key::LeftAlt) ||
				IsKeyDown(Key::RightAlt))
				modifiers = modifiers | Modifier::Alt;

			if (IsKeyDown(Key::LeftSuper) ||
				IsKeyDown(Key::RightSuper))
				modifiers = modifiers | Modifier::Super;

			return modifiers;
		}

		void SetKeyDown(Key key, bool down)
		{
			const auto index = static_cast<std::size_t>(key);
			if (key == Key::Unknown || index >= Keys.size())
				return;

			if (!UpdateButtonState(Keys[index], down))
				return;

			// Capture modifiers after applying this transition.
			Events.push_back({ InputCode::FromKey(key),
				down ? InputTransition::Pressed : InputTransition::Released, GetModifiers() });
		}

		// A native auto-repeat. A key that is not down yet (for example, held while
		// focus returned) starts a new press instead.
		void RepeatKey(Key key)
		{
			const auto index = static_cast<std::size_t>(key);
			if (key == Key::Unknown || index >= Keys.size())
				return;

			if (!Keys[index].Down)
			{
				SetKeyDown(key, true);
				return;
			}
			Events.push_back({ InputCode::FromKey(key), InputTransition::Repeated, GetModifiers() });
		}

		void ReleaseAllKeys()
		{
			for (std::size_t i = 0; i < Keys.size(); ++i)
			{
				if (!UpdateButtonState(Keys[i], false))
					continue;

				Events.push_back({ InputCode::FromKey(static_cast<Key>(i)), InputTransition::Released, Modifier::None });
			}
		}

		bool WasKeyPressed(Key key) const
		{
			return GetKeyState(key).Pressed;
		}

		bool WasKeyReleased(Key key) const
		{
			return GetKeyState(key).Released;
		}

		// Auto-repeat for held keys, for menus and text navigation. Gameplay uses
		// WasKeyPressed and IsKeyDown.
		bool WasKeyRepeated(Key key) const
		{
			for (const InputEvent& event : Events)
			{
				if (event.Code == InputCode::FromKey(key) && event.Transition == InputTransition::Repeated)
					return true;
			}
			return false;
		}

		bool WasKeyPressed(Key key, Modifier exactModifiers) const
		{
			for (const InputEvent& event : Events)
			{
				if (event.Code == InputCode::FromKey(key) &&
					event.Transition == InputTransition::Pressed &&
					event.Modifiers == exactModifiers)
				{
					return true;
				}
			}
			return false;
		}

		// A press or a release without a position. Both record the last cursor position.
		void SetMouseButtonDown(MouseButton button, bool down)
		{
			const auto index = static_cast<std::size_t>(button);
			if (index >= MouseButtons.size() || !UpdateButtonState(MouseButtons[index], down))
				return;
			Events.push_back({ InputCode::FromMouse(button),
				down ? InputTransition::Pressed : InputTransition::Released, GetModifiers(),
				HasCursorPosition ? CursorX : 0, HasCursorPosition ? CursorY : 0 });
		}

		void PressMouseButton(MouseButtonPress press)
		{
			const auto index = static_cast<std::size_t>(press.Button);
			if (index >= MouseButtons.size() || !UpdateButtonState(MouseButtons[index], true))
				return;
			Events.push_back({ InputCode::FromMouse(press.Button), InputTransition::Pressed, GetModifiers(),
				press.X, press.Y, press.FramebufferWidth, press.FramebufferHeight });
		}

		// A release with its position, as presses have: what picks through the drawn frame on release
		// (docs/CrowdsDesign.md, section 20).
		void ReleaseMouseButton(MouseButtonPress release)
		{
			const auto index = static_cast<std::size_t>(release.Button);
			if (index >= MouseButtons.size() || !UpdateButtonState(MouseButtons[index], false))
				return;
			Events.push_back({ InputCode::FromMouse(release.Button), InputTransition::Released, GetModifiers(),
				release.X, release.Y, release.FramebufferWidth, release.FramebufferHeight });
		}

		ButtonState GetState(InputCode code) const
		{
			if (code.Device == InputDevice::Mouse)
				return GetMouseButtonState(static_cast<MouseButton>(code.Value));
			return GetKeyState(code.GetKey());
		}

		bool HasMouseButtonDown() const
		{
			for (const ButtonState& state : MouseButtons)
			{
				if (state.Down)
					return true;
			}
			return false;
		}

		void ReleaseAllMouseButtons()
		{
			for (std::size_t i = 0; i < MouseButtons.size(); ++i)
			{
				if (UpdateButtonState(MouseButtons[i], false))
					Events.push_back({ InputCode::FromMouse(static_cast<MouseButton>(i)),
						InputTransition::Released, Modifier::None });
			}
		}

		void SetCursorPosition(std::int32_t x, std::int32_t y)
		{
			if (HasCursorPosition)
			{
				CursorDeltaX += x - CursorX;
				CursorDeltaY += y - CursorY;
			}
			HasCursorPosition = true;
			CursorX = x;
			CursorY = y;
		}

		void ResetCursorTracking()
		{
			HasCursorPosition = false;
		}

		void HandleFocusLost()
		{
			Composition = {};
			ReleaseAllKeys();
			ReleaseAllMouseButtons();
			ResetCursorTracking();
		}

		void AddScroll(float x, float y)
		{
			ScrollX += x;
			ScrollY += y;
		}

		void ClearTransientState()
		{
			for (ButtonState& state : Keys)
			{
				state.Pressed = false;
				state.Released = false;
			}
			for (ButtonState& state : MouseButtons)
			{
				state.Pressed = false;
				state.Released = false;
			}

			Events.clear();
			Typed.clear();
			CursorDeltaX = 0;
			CursorDeltaY = 0;
			ScrollX = 0.0f;
			ScrollY = 0.0f;
		}

	private:
		static bool UpdateButtonState(ButtonState& state, bool down)
		{
			if (state.Down == down)
				return false;
			state.Down = down;
			// Preserve both transitions within the same input snapshot.
			if (down)
				state.Pressed = true;
			else
				state.Released = true;
			return true;
		}
	};
}
