#include <Windows.h>

#include "Platform/PlatformLocale.hpp"

namespace Raven::Platform
{
	std::vector<std::string> GetPreferredLanguages()
	{
		// The user's display languages in their order, as a list of null-terminated names ending in an empty one.
		ULONG count = 0;
		ULONG length = 0;
		if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) || length == 0)
			return {};
		std::wstring names(length, L'\0');
		if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &length))
			return {};
		std::vector<std::string> result;
		for (std::size_t start = 0; start < names.size() && names[start] != L'\0';)
		{
			const auto end = names.find(L'\0', start);
			// Language names are ASCII letters, digits and hyphens.
			std::string tag;
			for (std::size_t index = start; index < end; ++index)
				if (names[index] < 0x80)
					tag += static_cast<char>(names[index]);
			if (!tag.empty())
				result.push_back(std::move(tag));
			start = end + 1;
		}
		return result;
	}
}
