#include <Windows.h>

#include "Platform/PlatformFiles.hpp"

#include <string>

namespace Raven::Platform
{
	std::optional<std::filesystem::path> GetEnvironmentPath(const char* name)
	{
		// Wide text, so a folder outside the ANSI code page keeps its name.
		const std::wstring wide(name, name + std::char_traits<char>::length(name));
		std::wstring value(MAX_PATH, L'\0');
		for (;;)
		{
			const DWORD length = GetEnvironmentVariableW(wide.c_str(), value.data(), static_cast<DWORD>(value.size()));
			if (length == 0)
				return std::nullopt;
			if (length < value.size())
			{
				value.resize(length);
				return std::filesystem::path(value);
			}
			value.resize(length);
		}
	}
}
