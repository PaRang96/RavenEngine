#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace Raven
{
	inline std::filesystem::path PathFromUtf8(std::string_view text)
	{
		return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
	}

	// Engine text is UTF-8. A path's string() is in the system code page instead: it garbles other
	// scripts in logs and throws for a character that code page lacks, such as a Korean user name on an
	// English Windows, so paths become text only through these.
	inline std::string PathToUtf8(const std::filesystem::path& path)
	{
		const auto text = path.u8string();
		return std::string(reinterpret_cast<const char*>(text.data()), text.size());
	}

	inline std::string GenericPathToUtf8(const std::filesystem::path& path)
	{
		const auto text = path.generic_u8string();
		return std::string(reinterpret_cast<const char*>(text.data()), text.size());
	}
}
