#pragma once

#include <chrono>
#include <filesystem>

// What every OS's crash handler shares (docs/ReleaseDesign.md, R2 and C1): the report folders' names,
// how many are kept, and how long a crashed thread waits for its report. The handlers themselves are
// per OS (Platform/<OS>/*Diagnostics.cpp, behind PlatformDiagnostics.hpp).
namespace Raven::Platform
{
	// How long a crashed thread waits for the report before the process ends anyway. Shortening it waits for a
	// forced crash measured in a full game (job workers, a larger dump, a scanned disk), not only the small R2 probe.
	inline constexpr std::chrono::milliseconds CrashReportTimeout{ 60'000 };

	// Makes `<folder>/<UTC time>/` for a new report, after removing the oldest so that ten remain with
	// it. Runs on the crash handler's writer thread; throws when no folder can be made.
	std::filesystem::path MakeCrashReportFolder(const std::filesystem::path& folder);
}
