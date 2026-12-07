#include "Platform/PlatformProcess.hpp"
#include "Platform/Posix/PosixError.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <crt_externs.h>
#endif

#include <memory>
#include <string>
#include <vector>

// Background builds on POSIX (docs/PlatformLayerDesign.md, Process area). Each build runs in its own
// process group, so cancelling it reaches the compilers CMake started and nothing else; that group is
// the counterpart of the Windows backend's job object. Unlike a job object, a group is not killed when
// the host itself dies: a build the host leaves behind finishes on its own and only writes its log.
namespace Raven::Platform
{
	namespace
	{
		// Owns one file descriptor.
		class Descriptor
		{
		public:
			explicit Descriptor(int value) noexcept : m_Value(value) {}
			~Descriptor()
			{
				if (m_Value >= 0)
					close(m_Value);
			}
			Descriptor(const Descriptor&) = delete;
			Descriptor& operator=(const Descriptor&) = delete;
			int Get() const noexcept { return m_Value; }

		private:
			int m_Value = -1;
		};

		class SpawnActions
		{
		public:
			SpawnActions()
			{
				if (const int error = posix_spawn_file_actions_init(&m_Actions))
					ThrowPosixError(error, "Initialize build process files");
			}
			~SpawnActions() { posix_spawn_file_actions_destroy(&m_Actions); }
			SpawnActions(const SpawnActions&) = delete;
			SpawnActions& operator=(const SpawnActions&) = delete;

			void Redirect(int from, int to)
			{
				if (const int error = posix_spawn_file_actions_adddup2(&m_Actions, from, to))
					ThrowPosixError(error, "Redirect build process output");
			}
			const posix_spawn_file_actions_t* Get() const noexcept { return &m_Actions; }

		private:
			posix_spawn_file_actions_t m_Actions{};
		};

		class SpawnAttributes
		{
		public:
			SpawnAttributes()
			{
				if (const int error = posix_spawnattr_init(&m_Attributes))
					ThrowPosixError(error, "Initialize build process attributes");
				// A new process group led by the build, signals unblocked, and the signals the host may
				// ignore (SIGPIPE) back to their defaults, since exec keeps ignored signals ignored.
				sigset_t none;
				sigemptyset(&none);
				sigset_t defaults;
				sigemptyset(&defaults);
				sigaddset(&defaults, SIGPIPE);
				short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#if defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
				// Only the three descriptors redirected below reach the build, as the Windows backend's
				// handle list does; elsewhere the engine opens its descriptors close-on-exec.
				flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
				if (const int error = posix_spawnattr_setflags(&m_Attributes, flags))
					ThrowPosixError(error, "Set build process attributes");
				posix_spawnattr_setpgroup(&m_Attributes, 0);
				posix_spawnattr_setsigmask(&m_Attributes, &none);
				posix_spawnattr_setsigdefault(&m_Attributes, &defaults);
			}
			~SpawnAttributes() { posix_spawnattr_destroy(&m_Attributes); }
			SpawnAttributes(const SpawnAttributes&) = delete;
			SpawnAttributes& operator=(const SpawnAttributes&) = delete;
			const posix_spawnattr_t* Get() const noexcept { return &m_Attributes; }

		private:
			posix_spawnattr_t m_Attributes{};
		};

		char** Environment() noexcept
		{
#if defined(__APPLE__)
			// A shared library cannot name `environ` directly on macOS.
			return *_NSGetEnviron();
#else
			return environ;
#endif
		}

		// Waits for `process`, retrying a wait that a signal interrupted.
		pid_t Reap(pid_t process, int& status, int options) noexcept
		{
			pid_t result = 0;
			do
				result = waitpid(process, &status, options);
			while (result < 0 && errno == EINTR);
			return result;
		}
	}

	struct BuildProcess
	{
		pid_t Process = -1;
		bool Finished = false;
		int ExitCode = 0;

		~BuildProcess()
		{
			if (Process <= 0 || Finished)
				return;
			// The build's whole group: CMake, Ninja and the compilers they started.
			kill(-Process, SIGKILL);
			int status = 0;
			Reap(Process, status, 0);
		}
	};

	BuildProcess* StartBuildProcess(const std::filesystem::path& executable,
		const std::vector<std::string>& arguments, const std::filesystem::path& log)
	{
		const Descriptor output(open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
		if (output.Get() < 0)
			ThrowErrno("Open build process log");
		const Descriptor input(open("/dev/null", O_RDONLY | O_CLOEXEC));
		if (input.Get() < 0)
			ThrowErrno("Open build process input");

		SpawnActions actions;
		actions.Redirect(input.Get(), STDIN_FILENO);
		actions.Redirect(output.Get(), STDOUT_FILENO);
		actions.Redirect(output.Get(), STDERR_FILENO);
		const SpawnAttributes attributes;

		// Arguments are UTF-8, which is what POSIX paths and command lines hold.
		const std::string program = executable.string();
		std::vector<char*> argv;
		argv.reserve(arguments.size() + 2);
		argv.push_back(const_cast<char*>(program.c_str()));
		for (const auto& argument : arguments)
			argv.push_back(const_cast<char*>(argument.c_str()));
		argv.push_back(nullptr);

		auto process = std::make_unique<BuildProcess>();
		if (const int error = posix_spawn(&process->Process, program.c_str(), actions.Get(), attributes.Get(),
			argv.data(), Environment()))
		{
			process->Process = -1;
			ThrowPosixError(error, "Start build process");
		}
		return process.release();
	}

	bool PollBuildProcess(BuildProcess& process, int& exitCode)
	{
		if (process.Finished)
		{
			exitCode = process.ExitCode;
			return true;
		}
		int status = 0;
		const pid_t result = Reap(process.Process, status, WNOHANG);
		if (result == 0)
			return false;
		if (result < 0)
			ThrowErrno("Poll build process");
		process.Finished = true;
		// A build ended by a signal reports 128 plus the signal, as shells do.
		process.ExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
		exitCode = process.ExitCode;
		return true;
	}

	void DestroyBuildProcess(BuildProcess* process) noexcept { delete process; }
}
