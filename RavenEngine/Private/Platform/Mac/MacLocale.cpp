#include "Platform/PlatformLocale.hpp"

#include <CoreFoundation/CoreFoundation.h>

#include <array>

namespace Raven::Platform
{
	// The languages in System Settings > General > Language & Region, in their order, as BCP 47 tags ("ko-KR",
	// "zh-Hans-CN"). macOS starts applications without the POSIX locale variables, so Posix/PosixLocale.cpp is not
	// used here.
	std::vector<std::string> GetPreferredLanguages()
	{
		std::vector<std::string> result;
		CFArrayRef languages = CFLocaleCopyPreferredLanguages();
		if (!languages)
			return result;
		for (CFIndex index = 0; index < CFArrayGetCount(languages); ++index)
		{
			const auto tag = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages, index));
			// Language tags are ASCII letters, digits and hyphens.
			std::array<char, 64> buffer{};
			if (tag && CFStringGetCString(tag, buffer.data(), buffer.size(), kCFStringEncodingASCII) && buffer[0])
				result.emplace_back(buffer.data());
		}
		CFRelease(languages);
		return result;
	}
}
