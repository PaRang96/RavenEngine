#pragma once

#include <string>
#include <string_view>

// Platform area: clipboard (docs/PlatformLayerDesign.md; docs/EditorDesign.md, section 3.4). Plain text in UTF-8.
// Implemented per OS under Platform/<OS>/, with Platform/Fallback/ keeping text inside the process where an OS has no
// backend yet (Capabilities.SystemClipboard). On the main thread.
namespace Raven::Platform
{
	// Empty when the clipboard holds no text or cannot be opened.
	std::string GetClipboardText();
	// False when the clipboard cannot be opened.
	bool SetClipboardText(std::string_view text);
}
