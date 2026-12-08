#include <Windows.h>

#include "Platform/PlatformClipboard.hpp"

#include <chrono>
#include <cstring>
#include <thread>

namespace Raven::Platform
{
	namespace
	{
		// The clipboard needs an owner window for SetClipboardData: a message-only window of the calling thread.
		class ClipboardOwner
		{
		public:
			ClipboardOwner()
			{
				m_Handle = CreateWindowExW(0, L"STATIC", L"RavenClipboard", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
					GetModuleHandleW(nullptr), nullptr);
			}
			~ClipboardOwner()
			{
				if (m_Handle)
					DestroyWindow(m_Handle);
			}
			ClipboardOwner(const ClipboardOwner&) = delete;
			ClipboardOwner& operator=(const ClipboardOwner&) = delete;
			HWND Get() const noexcept { return m_Handle; }

		private:
			HWND m_Handle = nullptr;
		};

		// Another program may hold the clipboard for a moment; a few short tries cover that.
		bool Open(HWND owner)
		{
			for (int attempt = 0; attempt < 5; ++attempt)
			{
				if (OpenClipboard(owner))
					return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return false;
		}
	}

	std::string GetClipboardText()
	{
		thread_local ClipboardOwner owner;
		if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !Open(owner.Get()))
			return {};
		std::string result;
		if (HANDLE data = GetClipboardData(CF_UNICODETEXT))
			if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data)))
			{
				const auto units = static_cast<int>(wcsnlen(text, GlobalSize(data) / sizeof(wchar_t)));
				const int size = WideCharToMultiByte(CP_UTF8, 0, text, units, nullptr, 0, nullptr, nullptr);
				if (size > 0)
				{
					result.resize(static_cast<std::size_t>(size));
					WideCharToMultiByte(CP_UTF8, 0, text, units, result.data(), size, nullptr, nullptr);
				}
				GlobalUnlock(data);
			}
		CloseClipboard();
		return result;
	}

	bool SetClipboardText(std::string_view text)
	{
		thread_local ClipboardOwner owner;
		const int units = text.empty() ? 0 :
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
		if (!text.empty() && units <= 0)
			return false;
		HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (static_cast<std::size_t>(units) + 1) * sizeof(wchar_t));
		if (!memory)
			return false;
		auto* wide = static_cast<wchar_t*>(GlobalLock(memory));
		if (units > 0)
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide, units);
		wide[units] = L'\0';
		GlobalUnlock(memory);
		if (!Open(owner.Get()))
		{
			GlobalFree(memory);
			return false;
		}
		EmptyClipboard();
		const bool placed = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
		CloseClipboard();
		// The clipboard owns the memory once placed.
		if (!placed)
			GlobalFree(memory);
		return placed;
	}
}
