#include "Platform/PlatformDiagnostics.hpp"
#include "Platform/CrashReports.hpp"
#include "Raven/Core/PathText.hpp"

#include <cxxabi.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/syscall.h>
#include <sys/ucontext.h>
#include <sys/utsname.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Raven::Platform
{
	namespace
	{
		constexpr std::size_t MaxThreads = 256;
		constexpr std::size_t MaxFrames = 128;
		constexpr std::size_t MaxFrameDistance = 16 * 1024 * 1024;
		constexpr std::size_t AlternateStackBytes = 64 * 1024;
		constexpr std::array<int, 5> CrashSignals{ SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };

		struct Registers
		{
			std::uintptr_t Pc = 0;
			std::uintptr_t Fp = 0;
			std::uintptr_t Sp = 0;
			std::uintptr_t Lr = 0;
		};

		struct ThreadSlot
		{
			std::atomic<pid_t> Tid{ 0 };
			pid_t ThreadId = 0;
			Registers Machine{};
			std::array<std::uintptr_t, MaxFrames> Frames{};
			std::size_t FrameCount = 0;
			std::array<char, 64> Name{};
			int Ready = 0;
			int Release = 0;
		};

		struct Crash
		{
			int Signal = SIGABRT;
			int Code = 0;
			std::uintptr_t Address = 0;
			pid_t Tid = 0;
			Registers Machine{};
		};

		struct HandlerState
		{
			CrashHandlerDesc Description;
			std::array<struct sigaction, CrashSignals.size()> PreviousCrashActions{};
			struct sigaction PreviousSampleAction{};
			stack_t PreviousStack{};
			void* AlternateStack = nullptr;
			std::size_t AlternateStackSize = 0;
			sem_t Wake{};
			pthread_t Writer{};
			bool WriterRunning = false;
			bool SampleActionInstalled = false;
			std::size_t CrashActionsInstalled = 0;
			bool StackInstalled = false;
			bool Installed = false;
			int SampleSignal = 0;
			Crash CrashInfo{};
			std::array<ThreadSlot, MaxThreads> Threads{};
			std::atomic<bool> Crashing = false;
			std::atomic<int> ExitCode = 128 + SIGABRT;
			int Stop = 0;
			int ReportDone = 0;
		};

		static_assert(std::atomic<pid_t>::is_always_lock_free);
		static_assert(std::atomic<bool>::is_always_lock_free);
		static_assert(std::atomic<int>::is_always_lock_free);
		static_assert(std::atomic<HandlerState*>::is_always_lock_free);

		HandlerState& State()
		{
			static HandlerState state;
			return state;
		}

		std::atomic<HandlerState*> ActiveState = nullptr;

		long CurrentTid() noexcept
		{
			return syscall(SYS_gettid);
		}

		void FutexWait(int* address, int expected, const timespec* timeout = nullptr) noexcept
		{
			syscall(SYS_futex, address, FUTEX_WAIT_PRIVATE, expected, timeout, nullptr, 0);
		}

		void FutexWake(int* address, int count) noexcept
		{
			syscall(SYS_futex, address, FUTEX_WAKE_PRIVATE, count, nullptr, nullptr, 0);
		}

		Registers ReadRegisters(const ucontext_t* context) noexcept
		{
			Registers registers;
			if (!context)
				return registers;
#if defined(__x86_64__)
			registers.Pc = static_cast<std::uintptr_t>(context->uc_mcontext.gregs[REG_RIP]);
			registers.Fp = static_cast<std::uintptr_t>(context->uc_mcontext.gregs[REG_RBP]);
			registers.Sp = static_cast<std::uintptr_t>(context->uc_mcontext.gregs[REG_RSP]);
#elif defined(__aarch64__)
			registers.Pc = static_cast<std::uintptr_t>(context->uc_mcontext.pc);
			registers.Fp = static_cast<std::uintptr_t>(context->uc_mcontext.regs[29]);
			registers.Sp = static_cast<std::uintptr_t>(context->uc_mcontext.sp);
			registers.Lr = static_cast<std::uintptr_t>(context->uc_mcontext.regs[30]);
#else
#error "Linux crash reports support x86_64 and aarch64"
#endif
			return registers;
		}

		void WriteStandardError(std::string_view text) noexcept
		{
			while (!text.empty())
			{
				const auto written = write(STDERR_FILENO, text.data(), text.size());
				if (written <= 0)
					return;
				text.remove_prefix(static_cast<std::size_t>(written));
			}
		}

		void WaitForReport(HandlerState& state) noexcept
		{
			const timespec timeout{ 60, 0 };
			while (__atomic_load_n(&state.ReportDone, __ATOMIC_ACQUIRE) == 0)
			{
				const long result = syscall(SYS_futex, &state.ReportDone, FUTEX_WAIT_PRIVATE, 0, &timeout, nullptr, 0);
				if (result == -1 && errno == ETIMEDOUT)
					_exit(state.ExitCode.load(std::memory_order_relaxed));
			}
			_exit(state.ExitCode.load(std::memory_order_relaxed));
		}

		void CrashSignalHandler(int signal, siginfo_t* information, void* context) noexcept
		{
			auto* state = ActiveState.load(std::memory_order_acquire);
			if (!state)
				_exit(128 + signal);
			if (state->Crashing.exchange(true, std::memory_order_relaxed))
				WaitForReport(*state);

			state->CrashInfo.Signal = signal;
			state->CrashInfo.Code = information ? information->si_code : 0;
			state->CrashInfo.Address = information && (signal == SIGSEGV || signal == SIGBUS || signal == SIGFPE)
				? reinterpret_cast<std::uintptr_t>(information->si_addr) : 0;
			state->CrashInfo.Tid = static_cast<pid_t>(CurrentTid());
			state->CrashInfo.Machine = ReadRegisters(static_cast<const ucontext_t*>(context));
			state->ExitCode.store(128 + signal, std::memory_order_relaxed);
			sem_post(&state->Wake);
			WaitForReport(*state);
		}

		ThreadSlot* FindSlot(HandlerState& state, pid_t tid) noexcept
		{
			for (auto& slot : state.Threads)
				if (slot.Tid.load(std::memory_order_relaxed) == tid)
					return &slot;
			return nullptr;
		}

		void SampleSignalHandler(int, siginfo_t* information, void* context) noexcept
		{
			auto* state = ActiveState.load(std::memory_order_acquire);
			if (!state || !information || information->si_code != SI_TKILL || information->si_pid != getpid())
				return;
			auto* slot = FindSlot(*state, static_cast<pid_t>(CurrentTid()));
			if (!slot)
				return;
			slot->Machine = ReadRegisters(static_cast<const ucontext_t*>(context));
			__atomic_store_n(&slot->Ready, 1, __ATOMIC_RELEASE);
			while (__atomic_load_n(&slot->Release, __ATOMIC_ACQUIRE) == 0)
				FutexWait(&slot->Release, 0);
		}

		bool ReadMemory(std::uintptr_t address, void* destination, std::size_t bytes) noexcept
		{
			iovec local{ destination, bytes };
			iovec remote{ reinterpret_cast<void*>(address), bytes };
			return syscall(SYS_process_vm_readv, getpid(), &local, 1, &remote, 1, 0) == static_cast<long>(bytes);
		}

		std::size_t Walk(const Registers& registers, std::array<std::uintptr_t, MaxFrames>& frames) noexcept
		{
			std::size_t count = 0;
			if (registers.Pc)
				frames[count++] = registers.Pc;
			if (registers.Lr && count < frames.size() && registers.Lr != registers.Pc)
				frames[count++] = registers.Lr;

			std::uintptr_t frame = registers.Fp;
			bool first = true;
			while (count < frames.size() && frame && frame % alignof(std::uintptr_t) == 0)
			{
				std::array<std::uintptr_t, 2> record{};
				if (!ReadMemory(frame, record.data(), sizeof(record)) || !record[1])
					break;
				if (record[0] <= frame || record[0] - frame > MaxFrameDistance)
					break;
				if (!(first && registers.Lr && record[1] == registers.Lr))
					frames[count++] = record[1];
				frame = record[0];
				first = false;
			}
			return count;
		}

		void ReadThreadName(pid_t tid, std::array<char, 64>& name) noexcept
		{
			std::array<char, 64> path{};
			const int length = std::snprintf(path.data(), path.size(), "/proc/self/task/%d/comm", tid);
			if (length <= 0 || static_cast<std::size_t>(length) >= path.size())
				return;
			const int file = open(path.data(), O_RDONLY | O_CLOEXEC);
			if (file < 0)
				return;
			const auto count = read(file, name.data(), name.size() - 1);
			close(file);
			if (count > 0 && name[static_cast<std::size_t>(count) - 1] == '\n')
				name[static_cast<std::size_t>(count) - 1] = '\0';
		}

		std::vector<pid_t> ReadThreadIds()
		{
			std::vector<pid_t> tids;
			DIR* directory = opendir("/proc/self/task");
			if (!directory)
				return tids;
			while (const auto* entry = readdir(directory))
			{
				char* end = nullptr;
				const long tid = std::strtol(entry->d_name, &end, 10);
				if (end != entry->d_name && *end == '\0' && tid > 0 && tid <= std::numeric_limits<pid_t>::max())
					tids.push_back(static_cast<pid_t>(tid));
			}
			closedir(directory);
			return tids;
		}

		std::size_t CaptureThreads(HandlerState& state)
		{
			const pid_t crashedTid = state.CrashInfo.Tid;
			ReadThreadName(crashedTid, state.Threads[0].Name);
			state.Threads[0].Machine = state.CrashInfo.Machine;
			state.Threads[0].FrameCount = Walk(state.CrashInfo.Machine, state.Threads[0].Frames);

			const pid_t writerTid = static_cast<pid_t>(CurrentTid());
			std::vector<ThreadSlot*> requested;
			std::size_t next = 1;
			for (const pid_t tid : ReadThreadIds())
			{
				if (tid == crashedTid || tid == writerTid || next == state.Threads.size())
					continue;
				auto& slot = state.Threads[next++];
				slot.Tid.store(tid, std::memory_order_relaxed);
				slot.ThreadId = tid;
				slot.Ready = 0;
				slot.Release = 0;
				slot.Machine = {};
				slot.FrameCount = 0;
				slot.Name = {};
				requested.push_back(&slot);
			}

			for (auto* slot : requested)
			{
				if (syscall(SYS_tgkill, getpid(), slot->Tid.load(std::memory_order_relaxed), state.SampleSignal) != 0)
					__atomic_store_n(&slot->Ready, -1, __ATOMIC_RELEASE);
			}

			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (std::chrono::steady_clock::now() < deadline &&
				std::ranges::any_of(requested, [](const ThreadSlot* slot)
					{ return __atomic_load_n(&slot->Ready, __ATOMIC_ACQUIRE) == 0; }))
				usleep(1000);

			for (auto* slot : requested)
			{
				if (__atomic_load_n(&slot->Ready, __ATOMIC_ACQUIRE) != 0)
				{
					ReadThreadName(slot->Tid.load(std::memory_order_relaxed), slot->Name);
					slot->FrameCount = Walk(slot->Machine, slot->Frames);
				}
				__atomic_store_n(&slot->Release, 1, __ATOMIC_RELEASE);
				FutexWake(&slot->Release, 1);
				slot->Tid.store(0, std::memory_order_relaxed);
			}
			return next;
		}

		std::string SignalName(int signal)
		{
			switch (signal)
			{
			case SIGSEGV: return "SIGSEGV";
			case SIGBUS: return "SIGBUS";
			case SIGFPE: return "SIGFPE";
			case SIGILL: return "SIGILL";
			case SIGABRT: return "SIGABRT";
			default: return std::format("signal {}", signal);
			}
		}

		std::string FileName(const char* path)
		{
			if (!path)
				return "?";
			const char* slash = std::strrchr(path, '/');
			return slash ? slash + 1 : path;
		}

		std::string DescribeFrame(std::size_t index, std::uintptr_t returnAddress)
		{
			const std::uintptr_t address = index == 0 ? returnAddress : returnAddress - 1;
			Dl_info info{};
			const bool found = dladdr(reinterpret_cast<const void*>(address), &info) != 0;
			const std::string image = found ? FileName(info.dli_fname) : "???";
			std::string symbol;
			if (found && info.dli_sname && info.dli_saddr)
			{
				int status = 0;
				std::unique_ptr<char, decltype(&std::free)> demangled(
					abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status), &std::free);
				const char* name = status == 0 && demangled ? demangled.get() : info.dli_sname;
				symbol = std::format("{} + {}", name, address - reinterpret_cast<std::uintptr_t>(info.dli_saddr));
			}
			else
				symbol = std::format("0x{:X}", address);
			return std::format("  {:<3} {:<32} 0x{:016X}  {}\n", index, image, address, symbol);
		}

		bool WriteStackReport(const std::filesystem::path& path, const HandlerState& state, std::size_t threadCount)
		{
			std::ofstream file(path, std::ios::binary);
			if (!file)
				return false;

			std::array<char, 4096> executable{};
			const auto executableLength = readlink("/proc/self/exe", executable.data(), executable.size() - 1);
			if (executableLength > 0)
				executable[static_cast<std::size_t>(executableLength)] = '\0';
			struct utsname system{};
			const std::string systemName = uname(&system) == 0
				? std::format("{} {} {}", system.sysname, system.release, system.machine) : "unknown";
			const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
			const auto& crash = state.CrashInfo;
			file << std::format("Raven crash report\nTime: {:%Y-%m-%d %H:%M:%S} UTC\nProcess: {} ({})\nSystem: {}\n",
				now, executable.data(), getpid(), systemName);
			file << std::format("Crash: {} (code {})", SignalName(crash.Signal), crash.Code);
			if (crash.Address)
				file << std::format(" at address 0x{:X}", crash.Address);
			file << '\n';
			if (threadCount == state.Threads.size())
				file << "Thread list capped at " << state.Threads.size() << " entries.\n";

			for (std::size_t thread = 0; thread < threadCount; ++thread)
			{
				const auto& trace = state.Threads[thread];
				const pid_t tid = thread == 0 ? crash.Tid : trace.ThreadId;
				file << std::format("\nThread {}{}{}{}:\n", tid, thread == 0 ? " (crashed)" : "",
					trace.Name[0] ? " " : "", trace.Name.data());
				if (thread != 0 && trace.FrameCount == 0 && __atomic_load_n(&trace.Ready, __ATOMIC_ACQUIRE) <= 0)
				{
					file << "  stack unavailable (thread did not respond to the sampling signal)\n";
					continue;
				}
				if (thread != 0 && trace.FrameCount == 0)
				{
					file << "  stack unavailable (no frame-pointer chain)\n";
					continue;
				}
				for (std::size_t frame = 0; frame < trace.FrameCount; ++frame)
					file << DescribeFrame(frame, trace.Frames[frame]);
			}
			return static_cast<bool>(file.flush());
		}

		void Report(HandlerState& state)
		{
			const auto crash = state.CrashInfo;
			std::filesystem::path report;
			bool written = false;
			try
			{
				const auto threadCount = CaptureThreads(state);
				report = MakeCrashReportFolder(state.Description.Folder);
				written = WriteStackReport(report / "crash.txt", state, threadCount);
			}
			catch (...)
			{
				WriteStandardError("[ERROR] Crash: the crash report could not be written\n");
			}

			const auto line = std::format("[ERROR] Crash: {} (code {}){}. Report: {}{}", SignalName(crash.Signal),
				crash.Code, crash.Address ? std::format(" at 0x{:X}", crash.Address) : "",
				PathToUtf8(report), written ? "" : " (no stack report could be written)");
			WriteStandardError(line + '\n');
			if (state.Description.WriteLog && !report.empty())
				state.Description.WriteLog(report, line);
			__atomic_store_n(&state.ReportDone, 1, __ATOMIC_RELEASE);
			FutexWake(&state.ReportDone, 1);
			_exit(state.ExitCode.load(std::memory_order_relaxed));
		}

		void* RunWriter(void*)
		{
			pthread_setname_np(pthread_self(), "Raven crash writer");
			auto& state = State();
			for (;;)
			{
				int result = 0;
				do
				{
					result = sem_wait(&state.Wake);
				} while (result != 0 && errno == EINTR);
				if (result != 0)
					_exit(state.ExitCode.load(std::memory_order_relaxed));
				if (__atomic_load_n(&state.Stop, __ATOMIC_ACQUIRE) != 0)
					return nullptr;
				Report(state);
			}
		}

		bool IsDebuggerAttached() noexcept
		{
			std::array<char, 4096> status{};
			const int file = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
			if (file < 0)
				return false;
			ssize_t count = 0;
			do
			{
				count = read(file, status.data(), status.size() - 1);
			} while (count < 0 && errno == EINTR);
			close(file);
			if (count <= 0)
				return false;
			const std::string_view contents(status.data(), static_cast<std::size_t>(count));
			const auto marker = contents.find("TracerPid:");
			if (marker == std::string_view::npos)
				return false;
			const char* value = status.data() + marker + std::string_view("TracerPid:").size();
			return std::strtol(value, nullptr, 10) != 0;
		}

		void Restore(HandlerState& state) noexcept
		{
			for (std::size_t index = state.CrashActionsInstalled; index > 0; --index)
				sigaction(CrashSignals[index - 1], &state.PreviousCrashActions[index - 1], nullptr);
			state.CrashActionsInstalled = 0;
			if (state.SampleActionInstalled)
			{
				sigaction(state.SampleSignal, &state.PreviousSampleAction, nullptr);
				state.SampleActionInstalled = false;
			}
			ActiveState.store(nullptr, std::memory_order_release);
			if (state.StackInstalled)
			{
				sigaltstack(&state.PreviousStack, nullptr);
				state.StackInstalled = false;
			}
			if (state.WriterRunning)
			{
				__atomic_store_n(&state.Stop, 1, __ATOMIC_RELEASE);
				sem_post(&state.Wake);
				pthread_join(state.Writer, nullptr);
				state.WriterRunning = false;
			}
			if (state.AlternateStack)
			{
				std::free(state.AlternateStack);
				state.AlternateStack = nullptr;
			}
			sem_destroy(&state.Wake);
			state.Installed = false;
		}
	}

	void InstallCrashHandler(const CrashHandlerDesc& description)
	{
		auto& state = State();
		if (state.Installed)
			throw std::logic_error("A crash handler is already installed");
		state.Description = description;
		state.Crashing = false;
		state.ExitCode = 128 + SIGABRT;
		state.Stop = 0;
		state.ReportDone = 0;
		for (auto& slot : state.Threads)
		{
			slot.Tid.store(0, std::memory_order_relaxed);
			slot.ThreadId = 0;
			slot.Ready = 0;
			slot.Release = 0;
			slot.FrameCount = 0;
		}

		if (state.SampleSignal == 0)
		{
			// Reserved while installed to sample other threads' register state.
			state.SampleSignal = SIGRTMIN + 6;
			if (state.SampleSignal > SIGRTMAX)
				throw std::runtime_error("no real-time signal is available for crash thread sampling");
		}
		if (sem_init(&state.Wake, 0, 0) != 0)
			throw std::system_error(errno, std::generic_category(), "sem_init");
		try
		{
			state.AlternateStack = std::malloc(AlternateStackBytes);
			if (!state.AlternateStack)
				throw std::bad_alloc();
			state.AlternateStackSize = AlternateStackBytes;
			if (sigaltstack(nullptr, &state.PreviousStack) != 0)
				throw std::system_error(errno, std::generic_category(), "sigaltstack");
			stack_t alternate{};
			alternate.ss_sp = state.AlternateStack;
			alternate.ss_size = state.AlternateStackSize;
			if (sigaltstack(&alternate, nullptr) != 0)
				throw std::system_error(errno, std::generic_category(), "sigaltstack");
			state.StackInstalled = true;

			const int writerResult = pthread_create(&state.Writer, nullptr, RunWriter, nullptr);
			if (writerResult != 0)
				throw std::system_error(writerResult, std::generic_category(), "pthread_create crash writer");
			state.WriterRunning = true;
			ActiveState.store(&state, std::memory_order_release);

			struct sigaction sampleAction{};
			sampleAction.sa_sigaction = SampleSignalHandler;
			sampleAction.sa_flags = SA_SIGINFO | SA_ONSTACK;
			sigfillset(&sampleAction.sa_mask);
			if (sigaction(state.SampleSignal, nullptr, &state.PreviousSampleAction) != 0)
				throw std::system_error(errno, std::generic_category(), "sigaction sample query");
			if (state.PreviousSampleAction.sa_handler != SIG_DFL)
				throw std::runtime_error("the reserved crash-sampling signal already has a handler");
			if (sigaction(state.SampleSignal, &sampleAction, nullptr) != 0)
				throw std::system_error(errno, std::generic_category(), "sigaction sample install");
			state.SampleActionInstalled = true;

			struct sigaction crashAction{};
			crashAction.sa_sigaction = CrashSignalHandler;
			crashAction.sa_flags = SA_SIGINFO | SA_ONSTACK;
			sigfillset(&crashAction.sa_mask);
			for (std::size_t index = 0; index < CrashSignals.size(); ++index)
			{
				if (sigaction(CrashSignals[index], &crashAction, &state.PreviousCrashActions[index]) != 0)
					throw std::system_error(errno, std::generic_category(), "sigaction crash install");
				++state.CrashActionsInstalled;
			}
			state.Installed = true;
		}
		catch (...)
		{
			Restore(state);
			throw;
		}
	}

	void RemoveCrashHandler() noexcept
	{
		auto& state = State();
		if (state.Installed || state.WriterRunning || state.AlternateStack)
			Restore(state);
	}

	bool BreakIntoDebugger() noexcept
	{
		if (!IsDebuggerAttached())
			return false;
		raise(SIGTRAP);
		return true;
	}
}
