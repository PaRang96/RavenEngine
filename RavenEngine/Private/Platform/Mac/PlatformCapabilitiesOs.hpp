#pragma once

// macOS follows Windows through these interfaces (M4). Build processes and game modules come from
// Platform/Posix/, the directory watch, key names and crash reports from Platform/Mac/. An area
// without a backend is provided by Platform/Fallback/ and stays false here until its backend lands.
namespace Raven::Platform
{
	inline constexpr PlatformCapabilities Capabilities{
		.Name = "macOS",
		.BuildProcesses = true,
		.GameModuleReload = true,
		.NativeDirectoryWatch = true,
		.NativeKeyNames = true,
		.CrashDumps = true,
	};
}
