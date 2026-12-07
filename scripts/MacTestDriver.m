// The macOS side of scripts/RavenHost.py: drives a running engine window from outside, as the Windows
// scripts do with PostMessage. Test-only and never linked into the engine: RavenHost builds it and loads
// it with DYLD_INSERT_LIBRARIES, and it does nothing unless RAVEN_TEST_DRIVER names a socket.
//
// One command per line on the socket, answered with one line ("ok ..." or "error ..."). Sizes and
// positions are in the window's pixels, origin at the top left of its content, as on Windows:
//   size                  -> ok <width> <height>        (none while there is no window yet)
//   resize <w> <h>        content size in pixels
//   key <keyCode> <0|1>   a virtual key code from Carbon's Events.h, released or pressed
//   click <x> <y> <0|1>   the left mouse button, released or pressed
//   placement             -> ok <x> <y> <w> <h>        content frame in points, from the main screen's top left
//   close                 asks the window to close, as its close button does
// Every command runs on the main thread, between the engine's event polls, so it lands where a real
// event would.
#import <AppKit/AppKit.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static NSWindow* EngineWindow(void)
{
	for (NSWindow* window in NSApp.windows)
		if ([NSStringFromClass([window class]) isEqualToString:@"RavenNativeWindow"])
			return window;
	return nil;
}

static NSString* Run(NSArray<NSString*>* words)
{
	NSWindow* window = EngineWindow();
	if (!window)
		return [words.firstObject isEqualToString:@"size"] ? @"none" : @"error no window";
	NSView* view = window.contentView;
	const CGFloat scale = window.backingScaleFactor;
	const NSString* command = words.firstObject;
	const NSUInteger count = words.count;
	if ([command isEqualToString:@"size"] && count == 1)
	{
		const NSRect pixels = [view convertRectToBacking:view.bounds];
		return [NSString stringWithFormat:@"ok %.0f %.0f", pixels.size.width, pixels.size.height];
	}
	if ([command isEqualToString:@"resize"] && count == 3)
	{
		[window setContentSize:NSMakeSize(words[1].doubleValue / scale, words[2].doubleValue / scale)];
		return @"ok";
	}
	if ([command isEqualToString:@"key"] && count == 3)
	{
		NSEvent* event = [NSEvent keyEventWithType:words[2].intValue ? NSEventTypeKeyDown : NSEventTypeKeyUp
			location:NSZeroPoint modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
			windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@""
			isARepeat:NO keyCode:(unsigned short)words[1].intValue];
		[window sendEvent:event];
		return @"ok";
	}
	if ([command isEqualToString:@"click"] && count == 4)
	{
		// Window coordinates have their origin at the bottom left, in points.
		const NSPoint point = [view convertPoint:NSMakePoint(words[1].doubleValue / scale,
			view.bounds.size.height - words[2].doubleValue / scale) toView:nil];
		NSEvent* event = [NSEvent mouseEventWithType:words[3].intValue ? NSEventTypeLeftMouseDown : NSEventTypeLeftMouseUp
			location:point modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime
			windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:words[3].intValue ? 1 : 0];
		[window sendEvent:event];
		return @"ok";
	}
	if ([command isEqualToString:@"placement"] && count == 1)
	{
		const NSRect frame = [window contentRectForFrameRect:window.frame];
		const CGFloat top = NSScreen.screens.firstObject.frame.size.height;
		return [NSString stringWithFormat:@"ok %.0f %.0f %.0f %.0f", frame.origin.x,
			top - frame.origin.y - frame.size.height, frame.size.width, frame.size.height];
	}
	if ([command isEqualToString:@"close"] && count == 1)
	{
		// RavenNativeWindow keeps itself open and records the request, like a click on its close button.
		[window performSelector:@selector(windowShouldClose:) withObject:window];
		return @"ok";
	}
	return [@"error unknown command " stringByAppendingString:[words componentsJoinedByString:@" "]];
}

static void Serve(int client)
{
	FILE* stream = fdopen(client, "r+");
	if (!stream)
	{
		close(client);
		return;
	}
	char line[256];
	while (fgets(line, sizeof line, stream))
	{
		NSArray<NSString*>* words = [[@(line) stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]
			componentsSeparatedByString:@" "];
		__block NSString* reply;
		dispatch_sync(dispatch_get_main_queue(), ^{ reply = Run(words); });
		fprintf(stream, "%s\n", reply.UTF8String);
		fflush(stream);
	}
	fclose(stream);
}

__attribute__((constructor)) static void StartDriver(void)
{
	const char* path = getenv("RAVEN_TEST_DRIVER");
	if (!path || !*path)
		return;
	// Child processes, such as the game build, must not load the driver too.
	unsetenv("DYLD_INSERT_LIBRARIES");
	struct sockaddr_un address = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof address.sun_path)
		return;
	strcpy(address.sun_path, path);
	const int server = socket(AF_UNIX, SOCK_STREAM, 0);
	unlink(path);
	if (server < 0 || bind(server, (struct sockaddr*)&address, sizeof address) != 0 || listen(server, 4) != 0)
	{
		fprintf(stderr, "RavenTestDriver: cannot listen on %s\n", path);
		return;
	}
	unsetenv("RAVEN_TEST_DRIVER");
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		for (;;)
		{
			const int client = accept(server, NULL, NULL);
			if (client >= 0)
				dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ Serve(client); });
		}
	});
}
