#define VK_USE_PLATFORM_WIN32_KHR

#include <vulkan/vulkan.h>
#include "Platform/Windows/Win32Window.hpp"
#include "Platform/Windows/Win32EventPump.hpp"
#include "Platform/Windows/Win32Input.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <windowsx.h>

namespace Raven
{
	namespace
	{
		constexpr wchar_t ClassName[] = L"RavenEngineWindow";

		void EnableDpiAwareness()
		{
			if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
			{
				const DWORD error = GetLastError();
				if (error != ERROR_ACCESS_DENIED)
					throw std::runtime_error(
						"Could not enable per-monitor DPI awareness: " +
						std::to_string(error));
			}

			// A previous call may have set the process mode already.
			if (!AreDpiAwarenessContextsEqual(
				GetThreadDpiAwarenessContext(),
				DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
				throw std::runtime_error("Window thread requires per-monitor v2 DPI awareness");
		}

		std::wstring ToWide(const std::string& text)
		{
			const int count = MultiByteToWideChar(
				CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0);

			if (count == 0)
				throw std::runtime_error("Invalid UTF-8 window title");

			std::wstring result(static_cast<std::size_t>(count), L'\0');
			if (MultiByteToWideChar(
				CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1,
				result.data(), count) == 0)
				throw std::runtime_error("Could not convert window title");

			return result;
		}

		std::string ToUtf8(const wchar_t* text, int count)
		{
			if (count <= 0)
				return {};
			const int size = WideCharToMultiByte(CP_UTF8, 0, text, count, nullptr, 0, nullptr, nullptr);
			std::string result(static_cast<std::size_t>(std::max(size, 0)), '\0');
			if (size > 0)
				WideCharToMultiByte(CP_UTF8, 0, text, count, result.data(), size, nullptr, nullptr);
			return result;
		}

		// UTF-8 bytes of the first `units` UTF-16 units of `text`.
		std::uint32_t Utf8Length(const std::wstring& text, std::size_t units)
		{
			units = std::min(units, text.size());
			return static_cast<std::uint32_t>(ToUtf8(text.data(), static_cast<int>(units)).size());
		}

		std::wstring ReadCompositionString(HIMC context, DWORD kind)
		{
			const LONG bytes = ImmGetCompositionStringW(context, kind, nullptr, 0);
			if (bytes <= 0)
				return {};
			std::wstring text(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
			ImmGetCompositionStringW(context, kind, text.data(), static_cast<DWORD>(bytes));
			return text;
		}

		LPCWSTR SystemCursor(CursorShape shape)
		{
			switch (shape)
			{
			case CursorShape::Text: return IDC_IBEAM;
			case CursorShape::Hand: return IDC_HAND;
			case CursorShape::Move: return IDC_SIZEALL;
			case CursorShape::ResizeHorizontal: return IDC_SIZEWE;
			case CursorShape::ResizeVertical: return IDC_SIZENS;
			case CursorShape::ResizeDiagonalDown: return IDC_SIZENWSE;
			case CursorShape::ResizeDiagonalUp: return IDC_SIZENESW;
			case CursorShape::NotAllowed: return IDC_NO;
			default: return IDC_ARROW;
			}
		}
	}

	Win32Window::Win32Window(const WindowDesc& desc)
		: m_Width(desc.Width), m_Height(desc.Height)
	{
		EnableDpiAwareness();

		const HINSTANCE instance = GetModuleHandleW(nullptr);

		WNDCLASSW windowClass{};
		windowClass.lpfnWndProc = &Win32Window::WindowProc;
		windowClass.hInstance = instance;
		windowClass.lpszClassName = ClassName;
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);

		if (!RegisterClassW(&windowClass) &&
			GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
			throw std::runtime_error("Could not register window class");

		RECT bounds{
			0, 0,
			static_cast<LONG>(desc.Width),
			static_cast<LONG>(desc.Height)
		};
		const DWORD style = desc.Borderless ? WS_POPUP : WS_OVERLAPPEDWINDOW;
		if (!AdjustWindowRect(&bounds, style, FALSE))
			throw std::runtime_error("Could not calculate window size");

		const std::wstring title = ToWide(desc.Title);
		m_Handle = CreateWindowExW(
			desc.Borderless ? WS_EX_TOPMOST : 0, ClassName, title.c_str(), style,
			desc.Position ? desc.Position->X : CW_USEDEFAULT,
			desc.Position ? desc.Position->Y : CW_USEDEFAULT,
			bounds.right - bounds.left,
			bounds.bottom - bounds.top,
			nullptr, nullptr, instance, this);

		if (!m_Handle)
			throw std::runtime_error("Could not create window");

		// No IME until a text field asks for it, so game keys never open a composition.
		ImmAssociateContextEx(m_Handle, nullptr, 0);
		ShowWindow(m_Handle, SW_SHOW);
		UpdateFramebufferSize(m_Handle, IsIconic(m_Handle) != FALSE);
	}

	Win32Window::~Win32Window()
	{
		if (m_Handle)
			DestroyWindow(m_Handle);
	}

	void Win32Window::PollEvents()
	{
		Win32EventPump::PollEvents();
		// Keyboard input reaches only the foreground window. Thread-local focus is not
		// enough: a window created behind another application is focused but receives no keys.
		m_Input.SetFocused(GetForegroundWindow() == m_Handle);
		m_Input.Publish();
	}

	bool Win32Window::ShouldClose() const
	{
		return m_ShouldClose || Win32EventPump::IsQuitRequested();
	}

	FramebufferState Win32Window::GetFramebufferState() const
	{
		return { m_Width, m_Height, m_FramebufferRevision };
	}

	void Win32Window::UpdateFramebufferSize(HWND handle, bool minimized)
	{
		std::uint32_t width = 0;
		std::uint32_t height = 0;

		if (!minimized)
		{
			RECT client{};
			if (GetClientRect(handle, &client))
			{
				width = static_cast<std::uint32_t>(client.right - client.left);
				height = static_cast<std::uint32_t>(client.bottom - client.top);
			}
		}

		if (width == m_Width && height == m_Height)
			return;

		m_Width = width;
		m_Height = height;
		++m_FramebufferRevision;
	}

	std::vector<const char*> Win32Window::GetRequiredVulkanInstanceExtensions() const
	{
		return {
		VK_KHR_SURFACE_EXTENSION_NAME,
		VK_KHR_WIN32_SURFACE_EXTENSION_NAME
		};
	}

	VkSurfaceKHR Win32Window::CreateVulkanSurface(VkInstance instance) const
	{
		VkWin32SurfaceCreateInfoKHR createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
		createInfo.hinstance = GetModuleHandleW(nullptr);
		createInfo.hwnd = m_Handle;

		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const VkResult result =
			vkCreateWin32SurfaceKHR(instance, &createInfo, nullptr, &surface);
		if (result != VK_SUCCESS)
			throw std::runtime_error(
				"vkCreateWin32SurfaceKHR failed: " + std::to_string(result));

		return surface;
	}

	float Win32Window::GetContentScale() const
	{
		const UINT dpi = m_Handle ? GetDpiForWindow(m_Handle) : 0;
		return dpi > 0 ? static_cast<float>(dpi) / USER_DEFAULT_SCREEN_DPI : 1.0f;
	}

	const InputState& Win32Window::GetInputState() const
	{
		return m_Input.GetState();
	}

	void Win32Window::SetTextInput(const TextInputArea* area)
	{
		if (!area)
		{
			if (!m_TextInput)
				return;
			CancelComposition();
			ImmAssociateContextEx(m_Handle, nullptr, 0);
			m_TextInput = false;
			return;
		}
		if (!m_TextInput)
		{
			ImmAssociateContextEx(m_Handle, nullptr, IACE_DEFAULT);
			m_TextInput = true;
		}
		else if (*area == m_TextArea)
			return;
		m_TextArea = *area;
		PlaceCandidateWindow();
	}

	void Win32Window::PlaceCandidateWindow() const
	{
		HIMC context = ImmGetContext(m_Handle);
		if (!context)
			return;
		const auto& area = m_TextArea;
		// Some IMEs place their candidates from the composition window, others from the candidate form; both are set,
		// and the candidates avoid the caret's rectangle.
		COMPOSITIONFORM composition{};
		composition.dwStyle = CFS_POINT;
		composition.ptCurrentPos = { area.X, area.Y };
		ImmSetCompositionWindow(context, &composition);
		CANDIDATEFORM candidate{};
		candidate.dwIndex = 0;
		candidate.dwStyle = CFS_EXCLUDE;
		candidate.ptCurrentPos = { area.X, area.Y + area.Height };
		candidate.rcArea = { area.X, area.Y, area.X + area.Width, area.Y + area.Height };
		ImmSetCandidateWindow(context, &candidate);
		ImmReleaseContext(m_Handle, context);
	}

	void Win32Window::CancelComposition()
	{
		if (!m_TextInput)
			return;
		if (HIMC context = ImmGetContext(m_Handle))
		{
			// The IME answers synchronously, on this thread; anything it delivers now was already kept by the UI.
			m_Cancelling = true;
			ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
			m_Cancelling = false;
			ImmReleaseContext(m_Handle, context);
		}
		m_Input.SetComposition({});
	}

	void Win32Window::ReadComposition(HWND handle, LPARAM flags)
	{
		if (m_Cancelling)
			return;
		HIMC context = ImmGetContext(handle);
		if (!context)
			return;
		if (flags & GCS_RESULTSTR)
		{
			const auto result = ReadCompositionString(context, GCS_RESULTSTR);
			if (!result.empty())
				m_Input.AddTypedText(ToUtf8(result.data(), static_cast<int>(result.size())));
		}
		TextComposition composition;
		if (flags & GCS_COMPSTR)
		{
			const auto text = ReadCompositionString(context, GCS_COMPSTR);
			composition.Text = ToUtf8(text.data(), static_cast<int>(text.size()));
			std::size_t caret = text.size();
			if (flags & GCS_CURSORPOS)
				caret = static_cast<std::size_t>(std::max<LONG>(0, ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0)));
			composition.Caret = Utf8Length(text, caret);
			if (flags & GCS_COMPATTR)
			{
				const LONG count = ImmGetCompositionStringW(context, GCS_COMPATTR, nullptr, 0);
				std::string attributes(static_cast<std::size_t>(std::max<LONG>(count, 0)), '\0');
				if (count > 0)
					ImmGetCompositionStringW(context, GCS_COMPATTR, attributes.data(), static_cast<DWORD>(count));
				std::size_t first = attributes.size();
				std::size_t last = 0;
				for (std::size_t index = 0; index < attributes.size(); ++index)
					if (attributes[index] == ATTR_TARGET_CONVERTED || attributes[index] == ATTR_TARGET_NOTCONVERTED)
					{
						first = std::min(first, index);
						last = index + 1;
					}
				if (first < last)
				{
					composition.TargetStart = Utf8Length(text, first);
					composition.TargetEnd = Utf8Length(text, last);
				}
			}
		}
		// A result without a new composition ends it.
		if ((flags & (GCS_COMPSTR | GCS_RESULTSTR)) != 0)
			m_Input.SetComposition(std::move(composition));
		ImmReleaseContext(handle, context);
	}

	void Win32Window::SetCursorShape(CursorShape shape)
	{
		if (shape == m_Cursor)
			return;
		m_Cursor = shape;
		// Shown at once when the pointer is over the client area; otherwise at the next WM_SETCURSOR.
		POINT point{};
		RECT client{};
		if (GetCursorPos(&point) && WindowFromPoint(point) == m_Handle && ScreenToClient(m_Handle, &point) &&
			GetClientRect(m_Handle, &client) && PtInRect(&client, point))
			ApplyCursor();
	}

	void Win32Window::SetSessionEndHandler(std::function<void()> handler)
	{
		m_SessionEnd = std::move(handler);
	}

	void Win32Window::ApplyCursor() const
	{
		SetCursor(m_Cursor == CursorShape::Hidden ? nullptr : LoadCursorW(nullptr, SystemCursor(m_Cursor)));
	}

	void Win32Window::UpdateMouseCapture(HWND handle)
	{
		if (m_Input.HasMouseButtonDown())
		{
			if (GetCapture() != handle)
				SetCapture(handle);
		}
		else
		{
			ReleaseMouseCapture(handle);
		}
	}

	void Win32Window::ReleaseMouseCapture(HWND handle)
	{
		if (GetCapture() == handle)
			ReleaseCapture();
	}

	LRESULT CALLBACK Win32Window::WindowProc(
		HWND handle, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WM_NCCREATE)
		{
			auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
			SetWindowLongPtrW(
				handle, GWLP_USERDATA,
				reinterpret_cast<LONG_PTR>(create->lpCreateParams));
		}

		auto* self = reinterpret_cast<Win32Window*>(
			GetWindowLongPtrW(handle, GWLP_USERDATA));

		if (self)
		{
			switch (message)
			{
			case WM_CLOSE:
			case WM_DESTROY:
				self->m_ShouldClose = true;
				return 0;
			case WM_ENDSESSION:
				// Windows may end the process once this returns, before the frame loop could unwind. A cancelled
				// shutdown sends FALSE.
				if (wParam)
				{
					if (self->m_SessionEnd)
						self->m_SessionEnd();
					self->m_ShouldClose = true;
				}
				return 0;
			case WM_SYSCOMMAND:
				// F10, Alt alone and Alt with a letter or Space would open the window menu, whose own message loop
				// stops the frames until the next key or click. The low four bits belong to Windows.
				if ((wParam & 0xFFF0) == SC_KEYMENU)
					return 0;
				break;
			case WM_SIZE:
				self->UpdateFramebufferSize(handle, wParam == SIZE_MINIMIZED);
				return 0;
			case WM_DPICHANGED:
			{
				const auto* bounds = reinterpret_cast<const RECT*>(lParam);
				SetWindowPos(
					handle, nullptr, bounds->left, bounds->top,
					bounds->right - bounds->left,
					bounds->bottom - bounds->top,
					SWP_NOZORDER | SWP_NOACTIVATE);

				self->UpdateFramebufferSize(handle, IsIconic(handle) != FALSE);
				return 0;
			}
			case WM_MOUSEMOVE:
			{
				const std::int32_t x = GET_X_LPARAM(lParam);
				const std::int32_t y = GET_Y_LPARAM(lParam);

				self->m_Input.SetCursorPosition(x, y);
				return 0;
			}
			case WM_MOUSEWHEEL:
			case WM_MOUSEHWHEEL:
			{
				const float steps =
					static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / 
					static_cast<float>(WHEEL_DELTA);
				
				if (message == WM_MOUSEWHEEL)
					self->m_Input.AddScroll(0.0f, steps);
				else
					self->m_Input.AddScroll(steps, 0.0f);

				return 0;
			}
			case WM_LBUTTONDOWN:
				self->m_Input.PressMouseButton({ MouseButton::Left, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_LBUTTONUP:
				self->m_Input.ReleaseMouseButton({ MouseButton::Left, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_RBUTTONDOWN:
				self->m_Input.SetCursorPosition(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
				self->m_Input.PressMouseButton({ MouseButton::Right, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_RBUTTONUP:
				self->m_Input.ReleaseMouseButton({ MouseButton::Right, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_MBUTTONDOWN:
				self->m_Input.PressMouseButton({ MouseButton::Middle, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_MBUTTONUP:
				self->m_Input.ReleaseMouseButton({ MouseButton::Middle, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return 0;
			case WM_XBUTTONDOWN:
			{
				const MouseButton button =
					GET_XBUTTON_WPARAM(wParam) == XBUTTON1
					? MouseButton::X1 : MouseButton::X2;
				self->m_Input.PressMouseButton({ button, GET_X_LPARAM(lParam),
					GET_Y_LPARAM(lParam), self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return TRUE;
			}
			case WM_XBUTTONUP:
			{
				const MouseButton button =
					GET_XBUTTON_WPARAM(wParam) == XBUTTON1
					? MouseButton::X1 : MouseButton::X2;
				self->m_Input.ReleaseMouseButton({ button, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam),
					self->m_Width, self->m_Height });
				self->UpdateMouseCapture(handle);
				return TRUE;
			}
			case WM_KEYDOWN:
			case WM_KEYUP:
			case WM_SYSKEYDOWN:
			case WM_SYSKEYUP:
			{
				const Key key = TranslateWin32Key(wParam, lParam);
				if (key == Key::Unknown)
					break;

				const bool down =
					message == WM_KEYDOWN || message == WM_SYSKEYDOWN;

				// Bit 30 (KF_REPEAT) marks auto-repeat of a key that was already down.
				if (down && (HIWORD(lParam) & KF_REPEAT) != 0)
					self->m_Input.RepeatKey(key);
				else
					self->m_Input.SetKeyDown(key, down);

				if (message == WM_KEYDOWN || message == WM_KEYUP)
					return 0;

				break;
			}
			case WM_CHAR:
			{
				const auto unit = static_cast<wchar_t>(wParam);
				if (IS_HIGH_SURROGATE(unit))
				{
					self->m_HighSurrogate = unit;
					return 0;
				}
				if (IS_LOW_SURROGATE(unit))
				{
					if (self->m_HighSurrogate != 0)
					{
						const wchar_t pair[2]{ self->m_HighSurrogate, unit };
						self->m_Input.AddTypedText(ToUtf8(pair, 2));
					}
					self->m_HighSurrogate = 0;
					return 0;
				}
				self->m_HighSurrogate = 0;
				// Control characters (Enter, Tab, Backspace, Esc, Ctrl+letter) stay keys.
				if (unit >= 0x20 && unit != 0x7F)
					self->m_Input.AddTypedText(ToUtf8(&unit, 1));
				return 0;
			}
			case WM_IME_SETCONTEXT:
				// The focused field draws the composition in place; the IME shows only its candidates.
				lParam &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
				break;
			case WM_IME_STARTCOMPOSITION:
				return 0;
			case WM_IME_COMPOSITION:
				// Read here and not passed on, so the result does not come again as WM_IME_CHAR.
				self->ReadComposition(handle, lParam);
				return 0;
			case WM_IME_ENDCOMPOSITION:
				self->m_Input.SetComposition({});
				return 0;
			case WM_IME_CHAR:
				return 0;
			case WM_SETCURSOR:
				if (LOWORD(lParam) == HTCLIENT)
				{
					self->ApplyCursor();
					return TRUE;
				}
				break;
			case WM_KILLFOCUS:
				self->m_Input.HandleFocusLost();
				self->ReleaseMouseCapture(handle);
				return 0;
			case WM_CAPTURECHANGED:
				self->m_Input.ReleaseAllMouseButtons();
				return 0;
			}
		}

		return DefWindowProcW(handle, message, wParam, lParam);
	}

	std::unique_ptr<Window> Window::Create(const WindowDesc& desc)
	{
		return std::make_unique<Win32Window>(desc);
	}
}
