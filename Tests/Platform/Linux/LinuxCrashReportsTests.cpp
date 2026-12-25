#include "Platform/PlatformDiagnostics.hpp"
#include "Support/Check.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#if defined(__linux__)
#include <cerrno>
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
#if defined(__linux__)
	struct RemoveDirectory
	{
		std::filesystem::path Path;
		~RemoveDirectory()
		{
			std::error_code error;
			std::filesystem::remove_all(Path, error);
		}
	};

	void WriteProbeLog(const std::filesystem::path& report, std::string_view crashLine) noexcept
	{
		try
		{
			std::ofstream log(report / "probe.log", std::ios::binary);
			log << "probe log entry\n" << crashLine << '\n';
		}
		catch (...)
		{
		}
	}

	void RunCrashProbe(int signal, std::string_view signalName)
	{
		const auto root = std::filesystem::temp_directory_path() /
			("RavenLinuxCrashReportsTests-" + std::to_string(getpid()) + "-" + std::to_string(signal));
		const bool created = std::filesystem::create_directory(root);
		RAVEN_CHECK(created);
		if (!created)
			return;
		const RemoveDirectory cleanup{ root };

		const pid_t child = fork();
		RAVEN_CHECK(child >= 0);
		if (child == 0)
		{
			Raven::Platform::CrashHandlerDesc description;
			description.Folder = root;
			description.WriteLog = WriteProbeLog;
			Raven::Platform::InstallCrashHandler(description);

			std::thread worker([] {
				pthread_setname_np(pthread_self(), "crash-worker");
				for (;;)
					pause();
			});
			static_cast<void>(worker);
			raise(signal);
			_exit(99);
		}
		if (child < 0)
			return;

		int status = 0;
		pid_t waited = 0;
		do
		{
			waited = waitpid(child, &status, 0);
		} while (waited < 0 && errno == EINTR);
		RAVEN_CHECK(waited == child);
		RAVEN_CHECK(WIFEXITED(status));
		if (WIFEXITED(status))
			RAVEN_CHECK(WEXITSTATUS(status) == 128 + signal);

		std::filesystem::path report;
		for (const auto& entry : std::filesystem::directory_iterator(root))
			if (entry.is_directory())
				report = entry.path();
		RAVEN_CHECK(!report.empty());
		if (!report.empty())
		{
			std::ifstream stackFile(report / "crash.txt", std::ios::binary);
			const std::string stack((std::istreambuf_iterator<char>(stackFile)), std::istreambuf_iterator<char>());
			RAVEN_CHECK(stack.find(signalName) != std::string::npos);
			const auto workerFrame = stack.find("crash-worker");
			RAVEN_CHECK(workerFrame != std::string::npos);
			if (workerFrame != std::string::npos)
			{
				const auto threadEnd = stack.find("\n\n", workerFrame);
				RAVEN_CHECK(stack.substr(workerFrame, threadEnd - workerFrame).find("0x") != std::string::npos);
			}

			std::ifstream logFile(report / "probe.log", std::ios::binary);
			const std::string log((std::istreambuf_iterator<char>(logFile)), std::istreambuf_iterator<char>());
			RAVEN_CHECK(log.find("probe log entry") != std::string::npos);
		}
	}
#endif
}

int main()
{
#if defined(__linux__)
	return RavenTests::Run("LinuxCrashReportsTests", []
	{
		RunCrashProbe(SIGSEGV, "SIGSEGV");
		RunCrashProbe(SIGBUS, "SIGBUS");
		RunCrashProbe(SIGFPE, "SIGFPE");
		RunCrashProbe(SIGILL, "SIGILL");
		RunCrashProbe(SIGABRT, "SIGABRT");
	});
#else
	return 0;
#endif
}
