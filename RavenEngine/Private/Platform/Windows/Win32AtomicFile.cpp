#include <Windows.h>

#include "Platform/PlatformFiles.hpp"
#include "Platform/Windows/Win32Error.hpp"

#include <chrono>
#include <system_error>
#include <thread>

namespace Raven::Platform
{
	namespace
	{
		// A virus scanner or indexer may hold the target open for a moment: the rename is retried for about
		// a fifth of a second before the save fails.
		constexpr int ReplaceRetries = 20;
		constexpr std::chrono::milliseconds ReplaceRetryDelay{ 10 };
	}

	void ReplaceSavedFile(const std::filesystem::path& temporary, const std::filesystem::path& target)
	{
		// The new contents reach the disk before the rename, so a power loss right after a save
		// leaves the old file or the new one, never an empty one. MOVEFILE_WRITE_THROUGH then makes
		// the rename itself durable.
		const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
			ThrowLastError("Open saved file to flush");
		const bool flushed = FlushFileBuffers(file) != 0;
		const auto flushError = GetLastError();
		CloseHandle(file);
		if (!flushed)
			ThrowWindowsError(flushError, "Flush saved file");
		for (int attempt = 0; ; ++attempt)
		{
			if (MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				return;
			const auto error = GetLastError();
			if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) || attempt == ReplaceRetries)
				ThrowWindowsError(error, "Replace saved file");
			std::this_thread::sleep_for(ReplaceRetryDelay);
		}
	}
}
