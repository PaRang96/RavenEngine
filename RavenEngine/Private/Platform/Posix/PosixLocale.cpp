#include "Platform/PlatformLocale.hpp"

#include <cstdlib>
#include <string_view>

namespace Raven::Platform
{
	// LANGUAGE lists languages in order ("ko:en"); otherwise LC_ALL, LC_MESSAGES or LANG names one locale
	// ("ko_KR.UTF-8"). macOS starts applications without them: its backend reads the system's preferred languages
	// when macOS work resumes.
	std::vector<std::string> GetPreferredLanguages()
	{
		const auto read = [](const char* name) -> std::string_view
		{
			const char* value = std::getenv(name);
			return value ? std::string_view(value) : std::string_view{};
		};
		std::string_view names = read("LANGUAGE");
		if (names.empty())
			for (const char* name : { "LC_ALL", "LC_MESSAGES", "LANG" })
				if (!(names = read(name)).empty())
					break;
		std::vector<std::string> result;
		while (!names.empty())
		{
			const auto end = names.find(':');
			auto name = names.substr(0, end);
			names = end == std::string_view::npos ? std::string_view{} : names.substr(end + 1);
			// Drop the encoding and modifier ("ko_KR.UTF-8@euro"); "C" and "POSIX" name no language.
			name = name.substr(0, name.find_first_of(".@"));
			if (name.empty() || name == "C" || name == "POSIX")
				continue;
			std::string tag(name);
			for (char& character : tag)
				if (character == '_')
					character = '-';
			result.push_back(std::move(tag));
		}
		return result;
	}
}
