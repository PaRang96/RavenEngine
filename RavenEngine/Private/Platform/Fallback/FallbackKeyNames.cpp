#include "Platform/PlatformInput.hpp"

namespace Raven::Platform
{
	// Platforms without native key names use the shared English names.
	std::string GetNativeKeyName(Key)
	{
		return {};
	}
}
