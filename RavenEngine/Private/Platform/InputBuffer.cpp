#include "Platform/InputBuffer.hpp"

#include <utility>

namespace Raven
{
	const InputState& InputBuffer::GetState() const
	{
		return m_Published;
	}

	void InputBuffer::Publish()
	{
		m_Published = m_Pending;
		m_Pending.ClearTransientState();
	}

	void InputBuffer::SetKeyDown(Key key, bool down)
	{
		m_Pending.SetKeyDown(key, down);
	}

	void InputBuffer::RepeatKey(Key key)
	{
		m_Pending.RepeatKey(key);
	}

	void InputBuffer::PressMouseButton(MouseButtonPress press)
	{
		m_Pending.PressMouseButton(press);
	}

	void InputBuffer::ReleaseMouseButton(MouseButtonPress release)
	{
		m_Pending.ReleaseMouseButton(release);
	}

	void InputBuffer::SetMouseButtonDown(MouseButton button, bool down)
	{
		m_Pending.SetMouseButtonDown(button, down);
	}

	void InputBuffer::SetCursorPosition(std::int32_t x, std::int32_t y)
	{
		m_Pending.SetCursorPosition(x, y);
	}

	void InputBuffer::AddScroll(float x, float y)
	{
		m_Pending.AddScroll(x, y);
	}

	void InputBuffer::HandleFocusLost()
	{
		m_Pending.HandleFocusLost();
	}

	void InputBuffer::AddTypedText(std::string_view text)
	{
		m_Pending.AddTypedText(text);
	}

	void InputBuffer::SetComposition(TextComposition composition)
	{
		m_Pending.Composition = std::move(composition);
	}

	void InputBuffer::SetFocused(bool focused)
	{
		m_Pending.Focused = focused;
	}

	void InputBuffer::ReleaseAllMouseButtons()
	{
		m_Pending.ReleaseAllMouseButtons();
	}

	bool InputBuffer::HasMouseButtonDown() const
	{
		return m_Pending.HasMouseButtonDown();
	}

	bool InputBuffer::IsKeyDown(Key key) const
	{
		return m_Pending.IsKeyDown(key);
	}
}
