#include "Platform/PlatformInput.hpp"
#include "Platform/Mac/MacKeyCodes.hpp"

#include <Carbon/Carbon.h>
#include <pthread.h>

#include <array>
#include <memory>
#include <mutex>
#include <optional>

// Key names on macOS: the character the active keyboard layout prints on a physical key, through
// UCKeyTranslate (docs/GameServicesDesign.md, FD-29). Keys that print no character (F1, the arrows,
// Escape) return empty, and callers use the shared English names, as they do for any key Windows
// cannot name. A layout behind an input method (Korean, Japanese) is the one that method types with.
namespace Raven::Platform
{
	namespace
	{
		// Text Input Sources may only be read on the main thread; other threads get the names the main
		// thread read last, or empty before it has read one.
		struct NameCache
		{
			std::mutex Mutex;
			std::array<std::optional<std::string>, InputState::KeyCount> Names;
		};

		NameCache& Cache()
		{
			static NameCache cache;
			return cache;
		}

		// The virtual key code of each key, found by running every code through the shared table, so both
		// directions use one table.
		const std::array<int, InputState::KeyCount>& KeyCodes()
		{
			static const auto codes = []
			{
				std::array<int, InputState::KeyCount> table;
				table.fill(-1);
				for (unsigned short code = 0; code <= MaxMacKeyCode; ++code)
				{
					const auto index = static_cast<std::size_t>(TranslateMacKeyCode(code));
					if (index != 0 && index < table.size() && table[index] < 0)
						table[index] = code;
				}
				return table;
			}();
			return codes;
		}

		struct CfRelease
		{
			void operator()(CFTypeRef value) const noexcept
			{
				if (value)
					CFRelease(value);
			}
		};
		using CfOwner = std::unique_ptr<const void, CfRelease>;

		std::string ToUtf8(CFStringRef text)
		{
			const CFIndex length = CFStringGetLength(text);
			const CFIndex capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
			std::string result(static_cast<std::size_t>(capacity), '\0');
			if (!CFStringGetCString(text, result.data(), capacity, kCFStringEncodingUTF8))
				return {};
			result.resize(std::char_traits<char>::length(result.c_str()));
			return result;
		}

		// The key's printed character under `layout`, upper-cased as a keycap shows it, or empty.
		std::string Translate(const UCKeyboardLayout* layout, int code)
		{
			UInt32 deadKeys = 0;
			UniChar characters[8]{};
			UniCharCount length = 0;
			// Display action with no modifiers and dead keys off: the base character of the key
			// ("^" on a French layout, not a pending accent).
			const OSStatus status = UCKeyTranslate(layout, static_cast<UInt16>(code), kUCKeyActionDisplay, 0,
				LMGetKbdType(), kUCKeyTranslateNoDeadKeysBit, &deadKeys, std::size(characters), &length, characters);
			if (status != noErr || length == 0)
				return {};
			// Control characters (Enter, Tab, Escape, the function keys' private-use codes) and a blank Space are
			// not labels; the shared English names say "Enter" and "Space".
			for (UniCharCount index = 0; index < length; ++index)
			{
				const UniChar character = characters[index];
				if (character <= 0x20 || character == 0x7F || character == 0xA0 || character == 0x3000 ||
					(character >= 0xF700 && character <= 0xF8FF))
					return {};
			}
			const CfOwner text(CFStringCreateWithCharacters(kCFAllocatorDefault, characters, static_cast<CFIndex>(length)));
			if (!text)
				return {};
			const CfOwner upper(CFStringCreateMutableCopy(kCFAllocatorDefault, 0, static_cast<CFStringRef>(text.get())));
			if (!upper)
				return {};
			CFStringUppercase(static_cast<CFMutableStringRef>(const_cast<void*>(upper.get())), nullptr);
			return ToUtf8(static_cast<CFStringRef>(upper.get()));
		}

		// The current layout's data, or none for a source that has no Unicode layout.
		std::optional<std::string> ReadName(int code)
		{
			CfOwner source(TISCopyCurrentKeyboardLayoutInputSource());
			auto* data = source ? static_cast<CFDataRef>(TISGetInputSourceProperty(
				static_cast<TISInputSourceRef>(const_cast<void*>(source.get())), kTISPropertyUnicodeKeyLayoutData)) : nullptr;
			if (!data)
			{
				source.reset(TISCopyCurrentASCIICapableKeyboardLayoutInputSource());
				data = source ? static_cast<CFDataRef>(TISGetInputSourceProperty(
					static_cast<TISInputSourceRef>(const_cast<void*>(source.get())), kTISPropertyUnicodeKeyLayoutData)) : nullptr;
			}
			if (!data)
				return std::nullopt;
			return Translate(reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(data)), code);
		}
	}

	std::string GetNativeKeyName(Key key)
	{
		const auto index = static_cast<std::size_t>(key);
		if (index == 0 || index >= InputState::KeyCount)
			return {};
		const int code = KeyCodes()[index];
		if (code < 0)
			return {};
		auto& cache = Cache();
		if (!pthread_main_np())
		{
			const std::scoped_lock lock(cache.Mutex);
			return cache.Names[index].value_or(std::string{});
		}
		auto name = ReadName(code);
		const std::scoped_lock lock(cache.Mutex);
		cache.Names[index] = name;
		return name.value_or(std::string{});
	}
}
