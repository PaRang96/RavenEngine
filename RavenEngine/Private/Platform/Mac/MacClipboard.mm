#include "Platform/PlatformClipboard.hpp"

#import <AppKit/AppKit.h>

namespace Raven::Platform
{
	// The general pasteboard, as other applications' Copy and Paste use it; plain text only.
	std::string GetClipboardText()
	{
		@autoreleasepool
		{
			NSString* text = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
			const char* utf8 = text.UTF8String;
			return utf8 ? std::string(utf8) : std::string();
		}
	}

	bool SetClipboardText(std::string_view text)
	{
		@autoreleasepool
		{
			NSString* value = [[NSString alloc] initWithBytes:text.data() length:text.size()
				encoding:NSUTF8StringEncoding];
			if (!value)
				return false;
			NSPasteboard* pasteboard = NSPasteboard.generalPasteboard;
			[pasteboard clearContents];
			return [pasteboard setString:value forType:NSPasteboardTypeString];
		}
	}
}
