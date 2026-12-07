#pragma once

// Linux follows Windows through these interfaces (M4). Until a backend lands, Platform/Fallback/
// provides it and the value here stays false; the backend's change sets it. Build processes and game
// modules are compiled from Platform/Posix/, shared with macOS, but stay false here until they are
// verified on Linux (docs/PlatformHandoff.md).
namespace Raven::Platform
{
	inline constexpr PlatformCapabilities Capabilities{
		.Name = "Linux",
		.BuildProcesses = false,
		.GameModuleReload = false,
		.NativeDirectoryWatch = false,
		.NativeKeyNames = false,
		.CrashDumps = false,
	};
}
