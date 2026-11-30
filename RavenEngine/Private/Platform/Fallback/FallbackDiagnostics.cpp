#include "Platform/PlatformDiagnostics.hpp"

// Until a platform writes crash dumps, a crash leaves only the log file written so far, and a failed
// assertion ends the process without stopping in a debugger
// (docs/PlatformHandoff.md, port contract; Capabilities.CrashDumps stays false).
namespace Raven::Platform
{
	bool InstallCrashHandler(const CrashHandlerDesc&)
	{
		return false;
	}

	void RemoveCrashHandler() noexcept
	{
	}

	bool BreakIntoDebugger() noexcept
	{
		return false;
	}
}
