#include "Platform/PlatformClipboard.hpp"

namespace Raven::Platform
{
	namespace
	{
		std::string& Stored()
		{
			static std::string text;
			return text;
		}
	}

	// macOS and Linux reach the system clipboard through their backends (NSPasteboard, X selections). Until then
	// copy and paste work inside the engine only.
	std::string GetClipboardText()
	{
		return Stored();
	}

	bool SetClipboardText(std::string_view text)
	{
		Stored() = std::string(text);
		return true;
	}
}
