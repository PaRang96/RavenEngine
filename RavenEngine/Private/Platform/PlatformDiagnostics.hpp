#pragma once

#include <filesystem>
#include <string_view>

// Platform area: diagnostics (docs/PlatformLayerDesign.md, docs/ReleaseDesign.md R2). Implemented
// per OS under Platform/<OS>/; Platform/Fallback/FallbackDiagnostics.cpp installs no handler and
// never breaks.
namespace Raven::Platform
{
	struct CrashHandlerDesc
	{
		// Each crash gets `<Folder>/<UTC time>/`, holding the dump and the log; the newest few are kept.
		std::filesystem::path Folder;
		// Players see a message naming the report folder, so they can send it (owner decision O2).
		bool ShowMessage = false;
		// Copies this run's log into the report folder and appends `crashLine`, on the handler's own
		// thread while the crashed thread waits. It must not throw.
		void (*WriteLog)(const std::filesystem::path& reportFolder, std::string_view crashLine) noexcept = nullptr;
	};

	// Installs the process's crash handler: unhandled exceptions, std::abort and std::terminate on
	// any thread, and the runtime's fatal checks. Does nothing where the platform has none
	// (Capabilities.CrashDumps is false). One handler at a time; RemoveCrashHandler restores the previous one.
	void InstallCrashHandler(const CrashHandlerDesc& description);
	void RemoveCrashHandler() noexcept;

	// Stops in an attached debugger, as a breakpoint would, and returns true; returns false at once
	// when no debugger is attached or the platform cannot tell (a failed RAVEN_ASSERT, R3).
	bool BreakIntoDebugger() noexcept;
}
