#define VK_USE_PLATFORM_METAL_EXT
#include "Platform/Mac/CocoaWindow.hpp"
#include "Platform/Mac/CocoaInput.hpp"

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

#include <cstdint>
#include <stdexcept>
#include <string>

// Keep native state here so the public header remains usable from C++.
@interface RavenNativeWindow : NSWindow <NSWindowDelegate>
@property(nonatomic) BOOL shouldClose;
@property(nonatomic, assign) Raven::InputBuffer* input;
@property(nonatomic) std::uint32_t drawableWidth;
@property(nonatomic) std::uint32_t drawableHeight;
@property(nonatomic) std::uint64_t framebufferRevision;
- (void)releaseInput;
- (void)updateDrawableSize;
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
	if (self.input && Raven::ApplyCocoaInputEvent(*self.input, event, self.contentView))
		return;
	[super sendEvent:event];
}

- (void)releaseInput
{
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
}

- (void)windowDidResize:(NSNotification*)notification
{
	[self updateDrawableSize];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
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
			NSView* view = window.contentView;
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

	std::unique_ptr<Window> Window::Create(const WindowDesc& desc)
	{
		return std::make_unique<CocoaWindow>(desc);
	}
}
