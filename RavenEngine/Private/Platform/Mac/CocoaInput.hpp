#pragma once

#include "Platform/InputBuffer.hpp"

#import <Cocoa/Cocoa.h>

namespace Raven
{
	// Records one AppKit event into the window's pending input (Platform/InputBuffer.hpp). Returns true
	// when AppKit's default key/scroll handling should be skipped.
	bool ApplyCocoaInputEvent(InputBuffer& input, NSEvent* event, NSView* view);
	void ReleaseCocoaInput(InputBuffer& input);
}
