#pragma once

#include "Raven/Core/Api.hpp"

#include <filesystem>
#include <source_location>
#include <string>
#include <string_view>

namespace Raven
{
	enum class LogLevel
	{
		Info, Warning, Error,
	};

	// Any thread may log, except the audio callback (it formats and allocates). While a LogSession
	// lives, Log only queues the line and returns; without one it writes to the console itself.
	RAVEN_API void Log(
		LogLevel level,
		std::string_view message,
		std::source_location location = std::source_location::current());

	struct LogSessionDesc
	{
		// Where this run's log file goes (the host passes `<user data>/Logs`); empty writes no file.
		std::filesystem::path Folder;
		// The file's first line after its start time, such as the game's name.
		std::string Header;
		// Where crash reports go (the host passes `<user data>/Crashes`); empty installs no crash
		// handler. Each crash gets a folder with a dump, where the platform writes one, and this
		// run's log up to the crash.
		std::filesystem::path CrashFolder;
		// Players are told where the report is, so they can send it (docs/ReleaseDesign.md, O2).
		bool ShowCrashMessage = false;
	};

	// One run of the host (docs/ReleaseDesign.md, R1 and R2): a logger thread writes the queued lines
	// to the console and to `<Folder>/<UTC start time>.log`, which keeps the newest runs, and a crash
	// handler writes reports to CrashFolder. The destructor removes the handler and writes every
	// queued line before it returns. One session at a time; a second one throws.
	class LogSession
	{
	public:
		RAVEN_API explicit LogSession(const LogSessionDesc& description);
		RAVEN_API ~LogSession();

		// This run's log file, or empty when none could be opened.
		RAVEN_API std::filesystem::path GetFilePath() const;

		LogSession(const LogSession&) = delete;
		LogSession& operator=(const LogSession&) = delete;
	};
}
