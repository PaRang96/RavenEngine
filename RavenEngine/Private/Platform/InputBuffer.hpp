#pragma once

#include "Raven/Platform/Input.hpp"

namespace Raven
{
	// Owned by one native window and used only on its event thread.
	// Native callbacks record pending input; PollEvents publishes the snapshot.
	class InputBuffer
	{
	public:
		const InputState& GetState() const;
		void Publish();

		void SetKeyDown(Key key, bool down);
		void RepeatKey(Key key);
		void PressMouseButton(MouseButtonPress press);
		void ReleaseMouseButton(MouseButtonPress release);
		void SetMouseButtonDown(MouseButton button, bool down);
		void SetCursorPosition(std::int32_t x, std::int32_t y);
		void AddScroll(float x, float y);
		void HandleFocusLost();
		void AddTypedText(std::string_view text);
		void SetComposition(TextComposition composition);
		void SetFocused(bool focused);
		void ReleaseAllMouseButtons();
		bool HasMouseButtonDown() const;
		// The pending state, for backends whose events report a modifier change without saying which key.
		bool IsKeyDown(Key key) const;

	private:
		InputState m_Pending{};
		InputState m_Published{};
	};
}
