#include "Platform/Mac/CocoaInput.hpp"
#include "Platform/Mac/MacKeyCodes.hpp"

#include <IOKit/hidsystem/IOLLEvent.h>

#include <cmath>

namespace Raven
{
	namespace
	{
		void UpdateModifierPair(InputBuffer& input, NSEventModifierFlags flags,
			NSEventModifierFlags genericMask, NSUInteger leftMask, NSUInteger rightMask,
			Key left, Key right, Key changedKey)
		{
			bool leftDown = false;
			bool rightDown = false;
			if (flags & genericMask)
			{
				if (flags & (leftMask | rightMask))
				{
					leftDown = (flags & leftMask) != 0;
					rightDown = (flags & rightMask) != 0;
				}
				else
				{
					// Some synthesized events omit the device-specific flags.
					leftDown = input.IsKeyDown(left);
					rightDown = input.IsKeyDown(right);
					if (changedKey == left)
						leftDown = !leftDown;
					else if (changedKey == right)
						rightDown = !rightDown;
					else if (!leftDown && !rightDown)
						leftDown = true;
				}
			}
			input.SetKeyDown(left, leftDown);
			input.SetKeyDown(right, rightDown);
		}

		void UpdateModifiers(InputBuffer& input, NSEventModifierFlags flags,
			Key changedKey = Key::Unknown)
		{
			UpdateModifierPair(input, flags, NSEventModifierFlagShift,
				NX_DEVICELSHIFTKEYMASK, NX_DEVICERSHIFTKEYMASK,
				Key::LeftShift, Key::RightShift, changedKey);
			UpdateModifierPair(input, flags, NSEventModifierFlagControl,
				NX_DEVICELCTLKEYMASK, NX_DEVICERCTLKEYMASK,
				Key::LeftControl, Key::RightControl, changedKey);
			UpdateModifierPair(input, flags, NSEventModifierFlagOption,
				NX_DEVICELALTKEYMASK, NX_DEVICERALTKEYMASK,
				Key::LeftAlt, Key::RightAlt, changedKey);
			UpdateModifierPair(input, flags, NSEventModifierFlagCommand,
				NX_DEVICELCMDKEYMASK, NX_DEVICERCMDKEYMASK,
				Key::LeftSuper, Key::RightSuper, changedKey);
			input.SetKeyDown(Key::CapsLock, (flags & NSEventModifierFlagCapsLock) != 0);
		}

	}

	void ReleaseCocoaInput(InputBuffer& input)
	{
		input.HandleFocusLost();
	}

	bool ApplyCocoaInputEvent(InputBuffer& input, NSEvent* event, NSView* view)
	{
		switch (event.type)
		{
		case NSEventTypeKeyDown:
		case NSEventTypeKeyUp:
		{
			UpdateModifiers(input, event.modifierFlags);
			const Key key = Platform::TranslateMacKeyCode(event.keyCode);
			// AppKit marks auto-repeat of a key that is already down, as Windows' KF_REPEAT does.
			if (event.type == NSEventTypeKeyDown && event.isARepeat)
				input.RepeatKey(key);
			else
				input.SetKeyDown(key, event.type == NSEventTypeKeyDown);
			return key != Key::Unknown;
		}
		case NSEventTypeFlagsChanged:
			UpdateModifiers(input, event.modifierFlags, Platform::TranslateMacKeyCode(event.keyCode));
			return true;
		case NSEventTypeMouseMoved:
		case NSEventTypeLeftMouseDragged:
		case NSEventTypeRightMouseDragged:
		case NSEventTypeOtherMouseDragged:
		case NSEventTypeLeftMouseDown:
		case NSEventTypeLeftMouseUp:
		case NSEventTypeRightMouseDown:
		case NSEventTypeRightMouseUp:
		case NSEventTypeOtherMouseDown:
		case NSEventTypeOtherMouseUp:
		case NSEventTypeScrollWheel:
			break;
		default:
			return false;
		}

		if (!view)
			return false;
		const NSPoint point = [view convertPoint:event.locationInWindow fromView:nil];
		// Leave title-bar controls alone, but retain drags/releases outside content.
		if (!NSPointInRect(point, view.bounds) && !input.HasMouseButtonDown())
			return false;
		const NSRect bounds = [view convertRectToBacking:view.bounds];
		const NSPoint pixel = [view convertPointToBacking:point];
		const auto x = pixel.x - NSMinX(bounds);
		const auto y = view.flipped ? pixel.y - NSMinY(bounds) : NSMaxY(bounds) - pixel.y;
		input.SetCursorPosition(static_cast<std::int32_t>(std::lround(x)),
			static_cast<std::int32_t>(std::lround(y)));

		const auto updateButton = [&input, bounds, x, y](MouseButton button, bool down)
		{
			if (down)
				input.PressMouseButton({ button, static_cast<std::int32_t>(std::floor(x)),
					static_cast<std::int32_t>(std::floor(y)),
					static_cast<std::uint32_t>(bounds.size.width),
					static_cast<std::uint32_t>(bounds.size.height) });
			else
				input.SetMouseButtonDown(button, false);
		};

		switch (event.type)
		{
		case NSEventTypeScrollWheel:
		{
			// Convert trackpad points to wheel-like steps; right/up are positive.
			const float scale = event.hasPreciseScrollingDeltas ? 0.1f : 1.0f;
			const float direction = event.directionInvertedFromDevice ? -1.0f : 1.0f;
			input.AddScroll(-static_cast<float>(event.scrollingDeltaX) * scale * direction,
				static_cast<float>(event.scrollingDeltaY) * scale * direction);
			return true;
		}
		case NSEventTypeLeftMouseDown:
		case NSEventTypeLeftMouseUp:
			updateButton(MouseButton::Left, event.type == NSEventTypeLeftMouseDown);
			break;
		case NSEventTypeRightMouseDown:
		case NSEventTypeRightMouseUp:
			updateButton(MouseButton::Right, event.type == NSEventTypeRightMouseDown);
			break;
		case NSEventTypeOtherMouseDown:
		case NSEventTypeOtherMouseUp:
			if (event.buttonNumber >= 2 && event.buttonNumber <= 4)
				updateButton(static_cast<MouseButton>(event.buttonNumber),
					event.type == NSEventTypeOtherMouseDown);
			break;
		default:
			break;
		}
		return false;
	}
}
