#include "Raven/Core/Log.hpp"
#include "Core/LogSession.hpp"
#include "Raven/Core/Assert.hpp"
#include "Core/LogHistory.hpp"
#include "Raven/Core/PathText.hpp"
#include "Platform/PlatformCapabilities.hpp"
#include "Platform/PlatformDiagnostics.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
		// Lines waiting for the logger thread; past this, lines are counted and dropped, so a flood
		// of messages never stalls the threads that log.
		constexpr std::size_t QueueCapacity = 8192;
		// Log files kept in a session's folder, this run's included.
		constexpr std::size_t KeptRuns = 10;
		// Problems kept for the on-screen diagnostics.
		constexpr std::size_t KeptProblems = 32;

		struct QueuedLine
		{
			std::chrono::system_clock::time_point Time;
			std::string Text;
		};

		struct LogState
		{
			std::mutex Mutex;
			std::deque<LoggedProblem> History;
			// The session's state; Active is set only while a LogSession lives.
			bool Active = false;
			bool Stopping = false;
			std::vector<QueuedLine> Queue;
			std::size_t Dropped = 0;
			std::condition_variable Wake;
			std::filesystem::path FilePath;
			std::thread Writer;
		};

		LogState& State()
		{
			static LogState state;
			return state;
		}

		const char* Label(LogLevel level)
		{
			switch (level)
			{
			case LogLevel::Info:
				return "INFO";
			case LogLevel::Warning:
				return "WARNING";
			case LogLevel::Error:
				return "ERROR";
			}
			return "UNKNOWN";
		}

		// Log times are UTC, so files sent from players in any time zone compare directly.
		std::string FormatTime(std::chrono::system_clock::time_point time)
		{
			return std::format("{:%F %T}", std::chrono::floor<std::chrono::milliseconds>(time));
		}

		// Removes the oldest logs so that, with the file about to be made, KeptRuns remain. Files that
		// cannot be removed (another running instance holds them) are left.
		void PruneLogs(const std::filesystem::path& folder)
		{
			std::vector<std::filesystem::path> logs;
			std::error_code error;
			for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
				if (entry->path().extension() == ".log" && entry->is_regular_file(error))
					logs.push_back(entry->path());
			// Names are start times, so name order is age order.
			std::ranges::sort(logs);
			while (logs.size() >= KeptRuns)
			{
				std::filesystem::remove(logs.front(), error);
				logs.erase(logs.begin());
			}
		}

		// Opens `<folder>/<start time>.log` without replacing a file another run made in the same second.
		std::ofstream OpenLogFile(const std::filesystem::path& folder, std::chrono::system_clock::time_point start,
			std::filesystem::path& path)
		{
			std::filesystem::create_directories(folder);
			PruneLogs(folder);
			const auto stamp = std::format("{:%Y%m%d-%H%M%S}", std::chrono::floor<std::chrono::seconds>(start));
			for (int attempt = 1; attempt <= 100; ++attempt)
			{
				path = folder / PathFromUtf8(attempt == 1 ? stamp + ".log" : std::format("{}-{}.log", stamp, attempt));
				std::ofstream file(path, std::ios::binary | std::ios::out | std::ios::noreplace);
				if (file)
					return file;
			}
			throw std::runtime_error("no free log file name in " + PathToUtf8(folder));
		}

		void WriteLines(std::ofstream& file, const std::filesystem::path& path)
		{
			auto& state = State();
			std::vector<QueuedLine> batch;
			for (;;)
			{
				std::size_t dropped = 0;
				{
					std::unique_lock lock(state.Mutex);
					state.Wake.wait(lock, [&] { return !state.Queue.empty() || state.Dropped != 0 || state.Stopping; });
					if (state.Queue.empty() && state.Dropped == 0)
						return;
					batch.swap(state.Queue);
					dropped = std::exchange(state.Dropped, 0);
				}
				if (dropped != 0)
					batch.push_back({ std::chrono::system_clock::now(),
						std::format("[WARNING] {} log lines were dropped: more than {} were waiting", dropped, QueueCapacity) });
				for (const auto& line : batch)
				{
					std::cerr << line.Text << '\n';
					if (file.is_open())
						file << FormatTime(line.Time) << ' ' << line.Text << '\n';
				}
				if (file.is_open() && !file.flush())
				{
					// A full disk or a removed folder: the console keeps every line.
					file.close();
					std::cerr << "[WARNING] The log file stopped at a write failure: " << PathToUtf8(path) << '\n';
				}
				batch.clear();
			}
		}
	}

	namespace
	{
		// The crash handler's log copy, on its own thread while the crashed one waits: this run's file
		// as written so far, then the lines still queued, then the recent problems, then the crash itself.
		// The logger thread may hold a batch it has taken from the queue but not written yet; the recent
		// problems repeat the last warnings and errors so those reach the report even then, at the cost of
		// showing some lines twice.
		void WriteCrashLog(const std::filesystem::path& report, std::string_view crashLine) noexcept
		{
			try
			{
				auto& state = State();
				std::vector<QueuedLine> queued;
				std::vector<LoggedProblem> problems;
				std::filesystem::path source;
				// The crashed thread may hold the mutex (it crashed inside Log), so the wait is short.
				std::unique_lock lock(state.Mutex, std::defer_lock);
				for (int attempt = 0; attempt < 50 && !lock.try_lock(); ++attempt)
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				if (lock.owns_lock())
				{
					queued = state.Queue;
					problems.assign(state.History.begin(), state.History.end());
					source = state.FilePath;
					lock.unlock();
				}
				const auto target = report / (source.empty() ? std::filesystem::path("crash.log") : source.filename());
				std::error_code error;
				if (!source.empty())
					std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, error);
				std::ofstream file(target, std::ios::binary | std::ios::app);
				for (const auto& line : queued)
					file << FormatTime(line.Time) << ' ' << line.Text << '\n';
				if (!problems.empty())
				{
					file << "--- Recent problems (warnings and errors, newest last; some repeat lines above): " << problems.size()
						<< '\n';
					for (const auto& problem : problems)
						file << '[' << Label(problem.Level) << "] " << problem.Message << '\n';
					file << "---\n";
				}
				file << FormatTime(std::chrono::system_clock::now()) << ' ' << crashLine << '\n';
			}
			catch (...)
			{
			}
		}
	}

	void Log(
		LogLevel level,
		std::string_view message,
		std::source_location location)
	{
		auto text = std::format("[{}] {}:{}: {}", Label(level), location.file_name(), location.line(), message);
		auto& state = State();
		{
			std::lock_guard lock(state.Mutex);
			if (level != LogLevel::Info)
			{
				if (state.History.size() == KeptProblems)
					state.History.pop_front();
				state.History.push_back({ level, std::string(message), std::chrono::steady_clock::now() });
			}
			if (!state.Active)
			{
				std::cerr << text << '\n';
				return;
			}
			if (state.Queue.size() == QueueCapacity)
			{
				++state.Dropped;
				return;
			}
			state.Queue.push_back({ std::chrono::system_clock::now(), std::move(text) });
		}
		state.Wake.notify_one();
	}

	void FailAssertion(std::string_view expression, std::string_view message, std::source_location location)
	{
		Log(LogLevel::Error, std::format("Assertion failed: {} ({})", message, expression), location);
		Platform::BreakIntoDebugger();
		std::abort();
	}

	std::vector<LoggedProblem> GetRecentProblems(std::chrono::steady_clock::duration window)
	{
		auto& state = State();
		std::lock_guard lock(state.Mutex);
		const auto now = std::chrono::steady_clock::now();
		std::vector<LoggedProblem> result;
		for (const auto& problem : state.History)
			if (now - problem.Time <= window)
				result.push_back(problem);
		return result;
	}

	LogSession::LogSession(const LogSessionDesc& description)
	{
		auto& state = State();
		const auto start = std::chrono::system_clock::now();
		std::ofstream file;
		std::filesystem::path path;
		std::string failure;
		if (!description.Folder.empty())
		{
			try
			{
				file = OpenLogFile(description.Folder, start, path);
				file << FormatTime(start) << " UTC: " << description.Header << '\n';
			}
			catch (const std::exception& error)
			{
				file = {};
				path.clear();
				failure = error.what();
			}
		}
		{
			std::lock_guard lock(state.Mutex);
			if (state.Active || state.Writer.joinable())
				throw std::logic_error("Only one LogSession may run at a time");
			state.Stopping = false;
			// The writer waits on this mutex, so it starts only after Active is set.
			state.Writer = std::thread([file = std::move(file), path]() mutable
			{
				try
				{
					WriteLines(file, path);
				}
				catch (...)
				{
					// Out of memory while formatting: the rest of the run logs to the console directly.
					auto& failed = State();
					std::lock_guard lock(failed.Mutex);
					failed.Active = false;
					failed.Queue.clear();
				}
			});
			state.Active = true;
			state.FilePath = path;
		}
		if (!failure.empty())
			Log(LogLevel::Warning, "No log file this run: " + failure);
		if (!description.CrashFolder.empty())
		{
			try
			{
				Platform::InstallCrashHandler({ description.CrashFolder, description.ShowCrashMessage, WriteCrashLog });
				if (Platform::Capabilities.CrashDumps)
					Log(LogLevel::Info, "Crash reports go to " + PathToUtf8(description.CrashFolder));
				else
					Log(LogLevel::Info, std::string("No crash dumps on ") + Platform::Capabilities.Name +
						" yet: a crash leaves the log written so far");
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, std::string("No crash reports this run: ") + error.what());
			}
		}
	}

	LogSession::~LogSession()
	{
		Platform::RemoveCrashHandler();
		auto& state = State();
		{
			std::lock_guard lock(state.Mutex);
			// Lines logged from here on go straight to the console; the writer drains what is queued.
			state.Active = false;
			state.Stopping = true;
		}
		state.Wake.notify_one();
		state.Writer.join();
		std::lock_guard lock(state.Mutex);
		state.FilePath.clear();
	}

	std::filesystem::path LogSession::GetFilePath() const
	{
		auto& state = State();
		std::lock_guard lock(state.Mutex);
		return state.FilePath;
	}
}
