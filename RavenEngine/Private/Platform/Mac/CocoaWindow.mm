#define VK_USE_PLATFORM_METAL_EXT
#include "Platform/Mac/CocoaWindow.hpp"
#include "Platform/Mac/CocoaInput.hpp"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace
{
	// UTF-8 bytes in the first `units` UTF-16 units of `text`, for offsets into TextComposition.
	std::uint32_t Utf8Offset(NSString* text, NSUInteger units)
	{
		units = std::min(units, text.length);
		return static_cast<std::uint32_t>([[text substringToIndex:units] lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
	}

	// Typed text without control characters (Return, Tab, Backspace, Esc stay keys, as WM_CHAR's are dropped on
	// Windows) and without the private-use characters AppKit gives function and arrow keys.
	std::string TypedUtf8(NSString* text)
	{
		NSMutableString* kept = [NSMutableString stringWithCapacity:text.length];
		for (NSUInteger index = 0; index < text.length; ++index)
		{
			const unichar unit = [text characterAtIndex:index];
			if (unit >= 0x20 && unit != 0x7F && !(unit >= 0xF700 && unit <= 0xF8FF))
				[kept appendFormat:@"%C", unit];
		}
		const char* utf8 = kept.UTF8String;
		return utf8 ? std::string(utf8) : std::string();
	}

	NSCursor* CursorFor(Raven::CursorShape shape)
	{
		using Raven::CursorShape;
		switch (shape)
		{
		case CursorShape::Text:
			return NSCursor.IBeamCursor;
		case CursorShape::Hand:
			return NSCursor.pointingHandCursor;
		// macOS has no four-way arrow; an open hand is its pointer for moving things.
		case CursorShape::Move:
			return NSCursor.openHandCursor;
		case CursorShape::ResizeHorizontal:
			return NSCursor.columnResizeCursor;
		case CursorShape::ResizeVertical:
			return NSCursor.rowResizeCursor;
		case CursorShape::ResizeDiagonalDown:
			return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopLeft
				inDirections:NSCursorFrameResizeDirectionsAll];
		case CursorShape::ResizeDiagonalUp:
			return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopRight
				inDirections:NSCursorFrameResizeDirectionsAll];
		case CursorShape::NotAllowed:
			return NSCursor.operationNotAllowedCursor;
		case CursorShape::Hidden:
		{
			// A cursor that draws nothing hides the pointer over this view only, as a null cursor does on Windows.
			static NSCursor* hidden = [[NSCursor alloc]
				initWithImage:[NSImage imageWithSize:NSMakeSize(16, 16) flipped:NO
					drawingHandler:^BOOL(NSRect) { return YES; }]
				hotSpot:NSZeroPoint];
			return hidden;
		}
		case CursorShape::Arrow:
			break;
		}
		return NSCursor.arrowCursor;
	}
}

// The window's content: shows the Metal layer, applies the cursor shape, and is the IME's client while a text field
// has focus (Window::SetTextInput). The window records every key as a key first; this view then adds what it types.
@interface RavenContentView : NSView <NSTextInputClient>
@property(nonatomic, assign) Raven::InputBuffer* input;
- (void)typeKey:(NSEvent*)event;
- (void)setTextInputArea:(const Raven::TextInputArea*)area;
- (void)cancelComposition;
- (void)setCursorShape:(Raven::CursorShape)shape;
@end

@implementation RavenContentView
{
	NSTrackingArea* _tracking;
	Raven::CursorShape _cursor;
	BOOL _textInput;
	Raven::TextInputArea _area;
	// The IME's composition; nil when it composes nothing.
	NSString* _marked;
	BOOL _cancelling;
}

- (BOOL)acceptsFirstResponder
{
	return YES;
}

// No input context while no text field has focus, so game keys never open a composition.
- (NSTextInputContext*)inputContext
{
	return _textInput ? [super inputContext] : nil;
}

// Keys reach the engine through the window's sendEvent:; one AppKit cannot name would otherwise beep.
- (void)keyDown:(NSEvent*)event
{
}

- (void)typeKey:(NSEvent*)event
{
	// Command and Control shortcuts type nothing, as Ctrl+letter types nothing on Windows.
	if (!self.input || (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)))
		return;
	if (_textInput)
		[self.inputContext handleEvent:event];
	else
		self.input->AddTypedText(TypedUtf8(event.characters));
}

- (void)setTextInputArea:(const Raven::TextInputArea*)area
{
	if (!area)
	{
		if (!_textInput)
			return;
		[self cancelComposition];
		[self.inputContext deactivate];
		_textInput = NO;
		return;
	}
	if (!_textInput)
	{
		_textInput = YES;
		[self.inputContext activate];
	}
	else if (*area == _area)
		return;
	_area = *area;
	[self.inputContext invalidateCharacterCoordinates];
}

- (void)cancelComposition
{
	if (!_textInput)
		return;
	// The IME may answer at once; what it delivers now was already kept by the UI.
	_cancelling = YES;
	[self.inputContext discardMarkedText];
	_cancelling = NO;
	_marked = nil;
	if (self.input)
		self.input->SetComposition({});
}

- (void)setCursorShape:(Raven::CursorShape)shape
{
	if (shape == _cursor)
		return;
	_cursor = shape;
	// Shown at once when the pointer is over the view; otherwise when it enters.
	const NSPoint point = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
	if (NSApp.active && NSPointInRect(point, self.visibleRect))
		[CursorFor(_cursor) set];
}

- (void)updateTrackingAreas
{
	[super updateTrackingAreas];
	if (!_tracking)
	{
		_tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect
			options:NSTrackingCursorUpdate | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect owner:self userInfo:nil];
		[self addTrackingArea:_tracking];
	}
}

- (void)cursorUpdate:(NSEvent*)event
{
	[CursorFor(_cursor) set];
}

// NSTextInputClient. The text field owns its value, so the view knows only the composition.
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange
{
	if (_cancelling || !self.input)
		return;
	NSString* text = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
	// A result without a new composition ends it.
	_marked = nil;
	self.input->SetComposition({});
	self.input->AddTypedText(TypedUtf8(text));
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange
{
	if (_cancelling || !self.input)
		return;
	NSString* text = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
	if (text.length == 0)
	{
		_marked = nil;
		self.input->SetComposition({});
		return;
	}
	_marked = [text copy];
	Raven::TextComposition composition;
	const char* utf8 = text.UTF8String;
	composition.Text = utf8 ? utf8 : "";
	composition.Caret = Utf8Offset(text, NSMaxRange(selectedRange));
	// The IME selects the part it is converting (a Japanese clause); Hangul selects nothing.
	if (selectedRange.length > 0)
	{
		composition.TargetStart = Utf8Offset(text, selectedRange.location);
		composition.TargetEnd = Utf8Offset(text, NSMaxRange(selectedRange));
	}
	self.input->SetComposition(std::move(composition));
}

- (void)unmarkText
{
	// The IME accepts the composition as it stands.
	if (_marked && self.input && !_cancelling)
	{
		self.input->SetComposition({});
		self.input->AddTypedText(TypedUtf8(_marked));
	}
	_marked = nil;
}

- (BOOL)hasMarkedText
{
	return _marked != nil;
}

- (NSRange)markedRange
{
	return _marked ? NSMakeRange(0, _marked.length) : NSMakeRange(NSNotFound, 0);
}

- (NSRange)selectedRange
{
	return NSMakeRange(_marked ? _marked.length : 0, 0);
}

- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText
{
	return @[];
}

- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
	return nil;
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
	return NSNotFound;
}

// The caret's rectangle on screen, so the IME's candidates open beside it.
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
	const CGFloat scale = self.window.backingScaleFactor > 0 ? self.window.backingScaleFactor : 1;
	const NSRect bounds = self.bounds;
	const NSRect caret = NSMakeRect(_area.X / scale, NSMaxY(bounds) - (_area.Y + _area.Height) / scale,
		_area.Width / scale, _area.Height / scale);
	return [self.window convertRectToScreen:[self convertRect:caret toView:nil]];
}

// Editing commands (deleteBackward:, moveLeft:) arrive as keys; the field handles those.
- (void)doCommandBySelector:(SEL)selector
{
}
@end

// Keep native state here so the public header remains usable from C++.
@interface RavenNativeWindow : NSWindow <NSWindowDelegate>
@property(nonatomic) BOOL shouldClose;
@property(nonatomic, assign) Raven::InputBuffer* input;
@property(nonatomic) std::uint32_t drawableWidth;
@property(nonatomic) std::uint32_t drawableHeight;
@property(nonatomic) std::uint64_t framebufferRevision;
@property(nonatomic) double refreshRate;
- (void)releaseInput;
- (void)updateDrawableSize;
@end

// Quit from the Dock or by an Apple event would end the process at once, without unwinding: unsaved edits and user
// data would be lost. It closes the windows instead, and the application ends as from their close button. The answer
// also cancels a log-out, which then has to be repeated: AppKit's "later" answer would stop the frame loop.
@interface RavenApplicationDelegate : NSObject <NSApplicationDelegate>
@end

@implementation RavenApplicationDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
	for (NSWindow* window in sender.windows)
		if ([window isKindOfClass:[RavenNativeWindow class]])
			[(RavenNativeWindow*)window windowShouldClose:window];
	return NSTerminateCancel;
}
@end

@implementation RavenNativeWindow
// A borderless window (WindowDesc::Borderless) would otherwise never take keyboard focus.
- (BOOL)canBecomeKeyWindow
{
	return YES;
}

- (BOOL)canBecomeMainWindow
{
	return YES;
}

- (BOOL)windowShouldClose:(NSWindow*)sender
{
	self.shouldClose = YES;
	[self releaseInput];
	[self updateDrawableSize];
	// Keep the native window alive until the Vulkan surface is destroyed.
	return NO;
}

- (void)windowWillClose:(NSNotification*)notification
{
	self.shouldClose = YES;
	[self releaseInput];
	[self updateDrawableSize];
}

- (void)windowDidResignKey:(NSNotification*)notification
{
	[self releaseInput];
}

- (void)sendEvent:(NSEvent*)event
{
	const bool handled = self.input && Raven::ApplyCocoaInputEvent(*self.input, event, self.contentView);
	// The key comes first and then what it types, as WM_CHAR follows WM_KEYDOWN; keys without a Key value
	// (international ones among them) still type.
	if (self.input && event.type == NSEventTypeKeyDown)
		[(RavenContentView*)self.contentView typeKey:event];
	if (!handled)
		[super sendEvent:event];
}

- (void)releaseInput
{
	// Focus loss ends a composition without delivering it.
	[(RavenContentView*)self.contentView cancelComposition];
	if (self.input)
		Raven::ReleaseCocoaInput(*self.input);
}

- (void)updateDrawableSize
{
	NSView* view = self.contentView;
	CAMetalLayer* layer = (CAMetalLayer*)view.layer;
	const NSSize size = (self.miniaturized || self.shouldClose || !view)
		? NSZeroSize : [view convertRectToBacking:view.bounds].size;
	const auto width = static_cast<std::uint32_t>(size.width);
	const auto height = static_cast<std::uint32_t>(size.height);
	if (width != self.drawableWidth || height != self.drawableHeight)
	{
		self.drawableWidth = width;
		self.drawableHeight = height;
		++self.framebufferRevision;
	}
	layer.contentsScale = self.backingScaleFactor;
	layer.drawableSize = size;
	// The screen's maximum is the rate of an adaptive (ProMotion) panel, which CoreGraphics' mode rate reports as 0.
	// A window with no screen sends this to nil and gets 0.
	self.refreshRate = static_cast<double>(self.screen.maximumFramesPerSecond);
}

- (void)windowDidResize:(NSNotification*)notification
{
	[self updateDrawableSize];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
	[self updateDrawableSize];
}

// A move to a display of the same scale changes no backing property, only the screen.
- (void)windowDidChangeScreen:(NSNotification*)notification
{
	[self updateDrawableSize];
}

- (void)windowDidMiniaturize:(NSNotification*)notification
{
	[self releaseInput];
	[self updateDrawableSize];
}

- (void)windowDidDeminiaturize:(NSNotification*)notification
{
	[self updateDrawableSize];
}
@end

namespace Raven
{
	namespace
	{
		NSWindowStyleMask StyleOf(const WindowDesc& desc)
		{
			if (desc.Borderless)
				return NSWindowStyleMaskBorderless;
			return NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
				NSWindowStyleMaskResizable;
		}

		// WindowDesc::Position is the window's top-left corner, measured from the top-left of the primary
		// display, in points (AppKit's unit, as Width and Height are); AppKit measures up from the bottom.
		void Place(NSWindow* window, const WindowDesc& desc)
		{
			if (!desc.Position)
			{
				[window center];
				return;
			}
			NSScreen* primary = NSScreen.screens.firstObject;
			const CGFloat top = primary ? NSMaxY(primary.frame) : 0;
			[window setFrameTopLeftPoint:NSMakePoint(desc.Position->X, top - desc.Position->Y)];
		}
	}

	CocoaWindow::CocoaWindow(const WindowDesc& desc)
	{
		@autoreleasepool
		{
			if (![NSThread isMainThread])
				throw std::runtime_error("Cocoa windows must be created on the main thread");

			NSString* title = [NSString stringWithUTF8String:desc.Title.c_str()];
			if (!title)
				throw std::runtime_error("Invalid UTF-8 window title");

			[NSApplication sharedApplication];
			// The application does not retain its delegate.
			static RavenApplicationDelegate* const delegate = [[RavenApplicationDelegate alloc] init];
			NSApp.delegate = delegate;
			[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
			[NSApp finishLaunching];

			RavenNativeWindow* window = [[RavenNativeWindow alloc]
				initWithContentRect:NSMakeRect(0, 0, desc.Width, desc.Height)
						  styleMask:StyleOf(desc)
							backing:NSBackingStoreBuffered
							  defer:NO];
			if (!window)
				throw std::runtime_error("Could not create Cocoa window");

			window.releasedWhenClosed = NO;
			window.input = &m_Input;
			window.acceptsMouseMovedEvents = YES;
			window.title = title;
			// Borderless windows stay above other windows, the menu bar included, so Width x Height can
			// cover one display for measurements, like the Windows topmost popup.
			if (desc.Borderless)
				window.level = NSMainMenuWindowLevel + 1;
			RavenContentView* view = [[RavenContentView alloc] initWithFrame:window.contentView.frame];
			view.input = &m_Input;
			window.contentView = view;
			[window makeFirstResponder:view];
			CAMetalLayer* layer = [CAMetalLayer layer];
			view.layer = layer;
			view.wantsLayer = YES;
			layer.delegate = (id<CALayerDelegate>)view;
			window.delegate = window;
			[window updateDrawableSize];
			Place(window, desc);
			[window makeKeyAndOrderFront:nil];
			[NSApp activate];
			m_WindowHandle = (__bridge_retained void*)window;
		}
	}

	CocoaWindow::~CocoaWindow()
	{
		@autoreleasepool
		{
			RavenNativeWindow* window = (__bridge_transfer RavenNativeWindow*)m_WindowHandle;
			window.delegate = nil;
			window.input = nullptr;
			((RavenContentView*)window.contentView).input = nullptr;
			[window close];
			m_WindowHandle = nullptr;
		}
	}

	void CocoaWindow::PollEvents()
	{
		@autoreleasepool
		{
			NSEvent* event;
			while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny
											   untilDate:[NSDate distantPast]
												  inMode:NSDefaultRunLoopMode
												 dequeue:YES]))
			{
				[NSApp sendEvent:event];
			}
			[NSApp updateWindows];
			// Keys reach only the key window of the active application, as they reach only the
			// foreground window on Windows.
			RavenNativeWindow* window = (__bridge RavenNativeWindow*)m_WindowHandle;
			m_Input.SetFocused(NSApp.active && window.keyWindow);
		}
		m_Input.Publish();
	}

	bool CocoaWindow::ShouldClose() const
	{
		return ((__bridge RavenNativeWindow*)m_WindowHandle).shouldClose;
	}

	FramebufferState CocoaWindow::GetFramebufferState() const
	{
		RavenNativeWindow* window = (__bridge RavenNativeWindow*)m_WindowHandle;
		return { window.drawableWidth, window.drawableHeight, window.framebufferRevision };
	}

	float CocoaWindow::GetContentScale() const
	{
		// Backing pixels per point: 2 on a Retina display, 1 otherwise, the counterpart of DPI / 96.
		const CGFloat scale = ((__bridge RavenNativeWindow*)m_WindowHandle).backingScaleFactor;
		return scale > 0 ? static_cast<float>(scale) : 1.0f;
	}

	double CocoaWindow::GetRefreshRate() const
	{
		return ((__bridge RavenNativeWindow*)m_WindowHandle).refreshRate;
	}

	std::vector<const char*> CocoaWindow::GetRequiredVulkanInstanceExtensions() const
	{
		return {
			VK_KHR_SURFACE_EXTENSION_NAME,
			VK_EXT_METAL_SURFACE_EXTENSION_NAME,
			VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
			VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
		};
	}

	VkSurfaceKHR CocoaWindow::CreateVulkanSurface(VkInstance instance) const
	{
		auto createMetalSurface = reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(
			vkGetInstanceProcAddr(instance, "vkCreateMetalSurfaceEXT"));
		if (!createMetalSurface)
			throw std::runtime_error("vkCreateMetalSurfaceEXT is unavailable");

		RavenNativeWindow* window = (__bridge RavenNativeWindow*)m_WindowHandle;
		VkMetalSurfaceCreateInfoEXT createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
		createInfo.pLayer = (CAMetalLayer*)window.contentView.layer;

		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const VkResult result = createMetalSurface(instance, &createInfo, nullptr, &surface);
		if (result != VK_SUCCESS)
			throw std::runtime_error("vkCreateMetalSurfaceEXT failed: " + std::to_string(result));
		return surface;
	}

	const InputState& CocoaWindow::GetInputState() const
	{
		return m_Input.GetState();
	}

	void CocoaWindow::SetTextInput(const TextInputArea* area)
	{
		@autoreleasepool
		{
			[(RavenContentView*)((__bridge RavenNativeWindow*)m_WindowHandle).contentView setTextInputArea:area];
		}
	}

	void CocoaWindow::CancelComposition()
	{
		@autoreleasepool
		{
			[(RavenContentView*)((__bridge RavenNativeWindow*)m_WindowHandle).contentView cancelComposition];
		}
	}

	void CocoaWindow::SetCursorShape(CursorShape shape)
	{
		@autoreleasepool
		{
			[(RavenContentView*)((__bridge RavenNativeWindow*)m_WindowHandle).contentView setCursorShape:shape];
		}
	}

	std::unique_ptr<Window> Window::Create(const WindowDesc& desc)
	{
		return std::make_unique<CocoaWindow>(desc);
	}
}
