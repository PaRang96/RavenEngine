#pragma once

// Linux follows Windows through these interfaces (M4). POSIX build processes, game modules, and
// the inotify directory watch are enabled; remaining platform areas use their fallbacks.
namespace Raven::Platform
{
	inline constexpr PlatformCapabilities Capabilities{
		.Name = "Linux",
		.BuildProcesses = true,
		.GameModuleReload = true,
		.NativeDirectoryWatch = true,
		.NativeKeyNames = false,
		.CrashDumps = false,
	};
}
