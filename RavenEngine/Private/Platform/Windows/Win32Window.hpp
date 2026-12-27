#pragma once

#include <Windows.h>
#include <imm.h>
#include "Raven/Platform/Window.hpp"
#include "Platform/InputBuffer.hpp"

namespace Raven
{
	class Win32Window : public Window
	{
	public:
		explicit Win32Window(const WindowDesc& desc);
		~Win32Window() override;

		Win32Window(const Win32Window&) = delete;
		Win32Window& operator=(const Win32Window&) = delete;

		void PollEvents() override;
		bool ShouldClose() const override;
		FramebufferState GetFramebufferState() const override;
		std::vector<const char*> GetRequiredVulkanInstanceExtensions() const override;
		VkSurfaceKHR CreateVulkanSurface(VkInstance instance) const override;
		const InputState& GetInputState() const override;
		float GetContentScale() const override;
		void SetTextInput(const TextInputArea* area) override;
		void SetCursorShape(CursorShape shape) override;
		void CancelComposition() override;
		void SetSessionEndHandler(std::function<void()> handler) override;

	private:
		static LRESULT CALLBACK WindowProc(
			HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
		
		void UpdateFramebufferSize(HWND handle, bool minimized);
		void UpdateMouseCapture(HWND handle);
		void ReleaseMouseCapture(HWND handle);
		void ReadComposition(HWND handle, LPARAM flags);
		void PlaceCandidateWindow() const;
		void ApplyCursor() const;

		HWND m_Handle = nullptr;
		std::uint32_t m_Width = 0;
		std::uint32_t m_Height = 0;
		std::uint64_t m_FramebufferRevision = 0;
		bool m_ShouldClose = false;
		InputBuffer m_Input{};
		// The IME is on only while a text field has focus (docs/EditorDesign.md, T9).
		bool m_TextInput = false;
		TextInputArea m_TextArea{};
		// Set while the window cancels a composition: a result the IME sends during the cancel is not delivered.
		bool m_Cancelling = false;
		// The first half of a UTF-16 surrogate pair from WM_CHAR, until its second half arrives.
		wchar_t m_HighSurrogate = 0;
		CursorShape m_Cursor = CursorShape::Arrow;
		std::function<void()> m_SessionEnd;
	};
}
