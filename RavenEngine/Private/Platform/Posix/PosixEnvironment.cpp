#include "Platform/PlatformFiles.hpp"

#include "Raven/Core/PathText.hpp"

#include <cstdlib>

namespace Raven::Platform
{
	std::optional<std::filesystem::path> GetEnvironmentPath(const char* name)
	{
		const char* value = std::getenv(name);
		if (!value || !*value)
			return std::nullopt;
		return PathFromUtf8(value);
	}
}
