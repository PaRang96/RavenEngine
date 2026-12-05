#pragma once

#include "Raven/Core/Api.hpp"

#include <filesystem>
#include <string>

// The host's logging session, outside the public tree: games never start one, and the public headers are the
// game contract, so changes here rebuild no game (docs/CodingRules.md, rule 10).
namespace Raven
{
	struct LogSessionDesc
	{
		// Where this run's log file goes (the host passes `<user data>/Logs`); empty writes no file.
		std::filesystem::path Folder;
		// The file's first line after its start time, such as the game's name.
		std::string Header;
		// Where crash reports go (the host passes `<user data>/Crashes`); empty installs no crash
		// handler. Each crash gets a folder with a dump, where the platform writes one, and a copy of
		// this run's log: the file as written so far and the lines still queued, then the last 32
		// warnings and errors (which cover lines the logger thread had taken but not yet written),
		// then the crash.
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
