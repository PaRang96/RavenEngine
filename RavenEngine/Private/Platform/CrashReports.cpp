#include "Platform/CrashReports.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace Raven::Platform
{
	namespace
	{
		// Crash reports kept in the folder, the new one included (C1).
		constexpr std::size_t KeptReports = 10;
		// Report folders tried for one second's time stamp before giving up.
		constexpr int MaxReportNameAttempts = 100;

		// Keeps the newest KeptReports - 1 report folders, so the new one makes KeptReports.
		void PruneReports(const std::filesystem::path& folder)
		{
			std::vector<std::filesystem::path> reports;
			std::error_code error;
			for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
				if (entry->is_directory(error))
					reports.push_back(entry->path());
			// Names are UTC times, so name order is age order.
			std::ranges::sort(reports);
			while (reports.size() >= KeptReports)
			{
				std::filesystem::remove_all(reports.front(), error);
				reports.erase(reports.begin());
			}
		}
	}

	std::filesystem::path MakeCrashReportFolder(const std::filesystem::path& folder)
	{
		std::filesystem::create_directories(folder);
		PruneReports(folder);
		const auto stamp = std::format("{:%Y%m%d-%H%M%S}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
		for (int attempt = 1; attempt <= MaxReportNameAttempts; ++attempt)
		{
			auto report = folder / PathFromUtf8(attempt == 1 ? stamp : std::format("{}-{}", stamp, attempt));
			if (std::filesystem::create_directory(report))
				return report;
		}
		throw std::runtime_error("no free crash report name");
	}
}
