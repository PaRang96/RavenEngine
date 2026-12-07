#include "Platform/PlatformDiagnostics.hpp"
#include "Platform/CrashReports.hpp"
#include "Raven/Core/PathText.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <cxxabi.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <typeinfo>

// The macOS diagnostics area: the crash handler (docs/ReleaseDesign.md, R2) and the debugger break (R3), the
// counterpart of Win32Diagnostics.cpp. Processor faults (bad memory access, a stack overflow, illegal and trap
// instructions) reach a Mach exception port that a writer thread, started at install, receives on: the kernel
// stops the crashed thread and nothing runs on its stack, which a stack overflow has used up. std::abort, which
// every std::terminate reaches (an uncaught exception, one leaving a thread or a noexcept function, a pure
// virtual call), raises SIGABRT on the aborting thread; its handler passes the thread's state to the writer the
// same way. The writer records every thread's stack and the loaded images in `crash.txt` (there is no minidump on
// macOS; `atos` turns the addresses into source lines with the build's symbols), has the log copied beside it,
// shows the player's message, and ends the process without the system's crash dialog. Like on Windows, the writer
// allocates, so a crash inside the allocator with its lock held stalls it until a watchdog thread ends the
// process after CrashReportTimeout without a report. With a debugger attached at install, faults go to the
// debugger instead.
namespace Raven::Platform
{
	namespace
	{
		// The writer runs the report on its own stack, never the crashed thread's.
		constexpr std::size_t WriterStackBytes = 512 * 1024;
		constexpr std::size_t WatchdogStackBytes = 64 * 1024;
		// Threads and frames recorded per thread; the crashed thread's innermost frames come first, which
		// is what a stack overflow's thousands of frames need.
		constexpr std::size_t MaxThreads = 512;
		constexpr std::size_t MaxFrames = 128;
		// A fault this close below a thread's stack, or with the stack pointer this close to its end, is a
		// stack overflow: the guard pages sit just below the stack.
		constexpr std::uintptr_t StackGuardReach = 1024 * 1024;
		constexpr std::uintptr_t StackEndSlack = 16 * 1024;
		constexpr exception_mask_t HandledExceptions =
			EXC_MASK_BAD_ACCESS | EXC_MASK_BAD_INSTRUCTION | EXC_MASK_ARITHMETIC | EXC_MASK_BREAKPOINT;
		// The kernel's message for exception_raise with 64-bit codes (EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES),
		// and Raven's own messages to the writer.
		constexpr mach_msg_id_t MachExceptionRaiseId = 2405;
		constexpr mach_msg_id_t AbortMessageId = 0x5256'0001;
		constexpr mach_msg_id_t StopMessageId = 0x5256'0002;

#if defined(__arm64__)
		using MachineState = arm_thread_state64_t;
		constexpr thread_state_flavor_t MachineFlavor = ARM_THREAD_STATE64;
		constexpr mach_msg_type_number_t MachineStateCount = ARM_THREAD_STATE64_COUNT;
		// User addresses fit in 47 bits; signed return addresses carry a code above them.
		std::uintptr_t Strip(std::uintptr_t address) noexcept { return address & ((std::uintptr_t{ 1 } << 47) - 1); }
		std::uintptr_t ProgramCounter(const MachineState& state) noexcept { return Strip(arm_thread_state64_get_pc(state)); }
		std::uintptr_t FramePointer(const MachineState& state) noexcept { return Strip(arm_thread_state64_get_fp(state)); }
		std::uintptr_t StackPointer(const MachineState& state) noexcept { return Strip(arm_thread_state64_get_sp(state)); }
		std::uintptr_t LinkRegister(const MachineState& state) noexcept { return Strip(arm_thread_state64_get_lr(state)); }
#elif defined(__x86_64__)
		using MachineState = x86_thread_state64_t;
		constexpr thread_state_flavor_t MachineFlavor = x86_THREAD_STATE64;
		constexpr mach_msg_type_number_t MachineStateCount = x86_THREAD_STATE64_COUNT;
		std::uintptr_t Strip(std::uintptr_t address) noexcept { return address; }
		std::uintptr_t ProgramCounter(const MachineState& state) noexcept { return state.__rip; }
		std::uintptr_t FramePointer(const MachineState& state) noexcept { return state.__rbp; }
		std::uintptr_t StackPointer(const MachineState& state) noexcept { return state.__rsp; }
		std::uintptr_t LinkRegister(const MachineState&) noexcept { return 0; }
#else
#error "MacDiagnostics.cpp supports arm64 and x86_64"
#endif

#pragma pack(push, 4)
		// The layout MIG generates for mach_exception_raise's request.
		struct ExceptionMessage
		{
			mach_msg_header_t Header;
			mach_msg_body_t Body;
			mach_msg_port_descriptor_t Thread;
			mach_msg_port_descriptor_t Task;
			NDR_record_t Ndr;
			exception_type_t Exception;
			mach_msg_type_number_t CodeCount;
			std::int64_t Codes[2];
		};

		// From the SIGABRT handler; the thread's state is in HandlerState::AbortState.
		struct AbortMessage
		{
			mach_msg_header_t Header;
			thread_t Thread;
		};
#pragma pack(pop)

		union ReceivedMessage
		{
			mach_msg_header_t Header;
			ExceptionMessage Exception;
			AbortMessage Abort;
			// Room for the kernel's trailer.
			std::byte Bytes[1024];
		};

		struct ThreadTrace
		{
			thread_t Port = MACH_PORT_NULL;
			std::uint64_t Id = 0;
			std::array<char, 64> Name{};
			std::size_t Count = 0;
			std::array<std::uintptr_t, MaxFrames> Frames{};
		};

		struct Crash
		{
			std::string Description;
			// The exception or signal named in the crash line, for example "EXC_BAD_ACCESS, SIGSEGV".
			std::string Kind;
			// The signal a default handler would have ended the process with; the exit code is 128 + it, as
			// shells report a process ended by a signal.
			int Signal = SIGABRT;
			thread_t Thread = MACH_PORT_NULL;
			MachineState State{};
			bool HasState = false;
			// Whether the crash was raised by a call (std::abort) rather than a faulting instruction, whose
			// address is worth naming.
			bool Raised = false;
		};

		struct HandlerState
		{
			CrashHandlerDesc Description;
			bool Installed = false;
			mach_port_t Port = MACH_PORT_NULL;
			bool ExceptionPortsSet = false;
			std::array<exception_mask_t, EXC_TYPES_COUNT> PreviousMasks{};
			std::array<mach_port_t, EXC_TYPES_COUNT> PreviousPorts{};
			std::array<exception_behavior_t, EXC_TYPES_COUNT> PreviousBehaviors{};
			std::array<thread_state_flavor_t, EXC_TYPES_COUNT> PreviousFlavors{};
			mach_msg_type_number_t PreviousCount = 0;
			struct sigaction PreviousAbort{};
			std::terminate_handler PreviousTerminate = nullptr;
			pthread_t Writer{};
			pthread_t Watchdog{};
			bool WriterRunning = false;
			bool WatchdogRunning = false;
			thread_t WatchdogThread = MACH_PORT_NULL;
			// Started wakes the watchdog when a report begins; Written stops it once the files are written.
			semaphore_t Started = MACH_PORT_NULL;
			semaphore_t Written = MACH_PORT_NULL;
			std::atomic<bool> Stop = false;
			std::atomic<bool> Crashing = false;
			std::atomic<int> ExitCode = 128 + SIGABRT;
			MachineState AbortState{};
			// What std::terminate saw: the exception that nothing caught, if any.
			std::array<char, 512> Uncaught{};
			std::atomic<bool> HasUncaught = false;
			// Allocated at install: nothing is allocated while other threads are suspended.
			std::unique_ptr<std::array<ThreadTrace, MaxThreads>> Traces;
		};

		HandlerState& State()
		{
			static HandlerState state;
			return state;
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

		bool IsDebuggerAttached() noexcept
		{
			kinfo_proc info{};
			std::size_t size = sizeof(info);
			int name[] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid() };
			return sysctl(name, 4, &info, &size, nullptr, 0) == 0 && (info.kp_proc.p_flag & P_TRACED) != 0;
		}

		// Reads a word of this process's memory without faulting on a bad address.
		bool ReadWord(std::uintptr_t address, std::uintptr_t& value) noexcept
		{
			vm_size_t size = 0;
			return vm_read_overwrite(mach_task_self(), address, sizeof(value), reinterpret_cast<vm_address_t>(&value), &size) ==
				KERN_SUCCESS && size == sizeof(value);
		}

		// The return addresses on a stack, from its frame records (Apple's ABIs keep the frame pointer).
		std::size_t Walk(const MachineState& state, std::array<std::uintptr_t, MaxFrames>& frames) noexcept
		{
			std::size_t count = 0;
			frames[count++] = ProgramCounter(state);
			// A leaf function may not have saved the link register in a frame record yet, so it counts as the
			// caller unless the first record repeats it.
			const std::uintptr_t link = LinkRegister(state);
			if (link != 0)
				frames[count++] = link;
			std::uintptr_t frame = FramePointer(state);
			for (bool first = true; count < frames.size() && frame != 0 && frame % sizeof(std::uintptr_t) == 0; first = false)
			{
				std::uintptr_t next = 0;
				std::uintptr_t returnAddress = 0;
				if (!ReadWord(frame, next) || !ReadWord(frame + sizeof(std::uintptr_t), returnAddress) || returnAddress == 0)
					break;
				returnAddress = Strip(returnAddress);
				if (!(first && link != 0 && returnAddress == link))
					frames[count++] = returnAddress;
				// Frames move up the stack; anything else is a broken chain.
				if (Strip(next) <= frame)
					break;
				frame = Strip(next);
			}
			return count;
		}

		bool ReadState(thread_t thread, MachineState& state) noexcept
		{
			mach_msg_type_number_t count = MachineStateCount;
			return thread_get_state(thread, MachineFlavor, reinterpret_cast<thread_state_t>(&state), &count) == KERN_SUCCESS;
		}

		// Records every thread but the writer and the watchdog, with the crashed thread first. Other threads
		// are suspended only while their stacks are read, and nothing is allocated meanwhile, since a
		// suspended thread may hold the allocator's lock.
		std::size_t CaptureThreads(HandlerState& state, const Crash& crash)
		{
			auto& traces = *state.Traces;
			thread_act_array_t threads = nullptr;
			mach_msg_type_number_t threadCount = 0;
			if (task_threads(mach_task_self(), &threads, &threadCount) != KERN_SUCCESS)
				threadCount = 0;
			const thread_t self = mach_thread_self();
			std::size_t count = 0;
			auto record = [&](thread_t thread, const MachineState* known)
			{
				if (count == traces.size())
					return;
				auto& trace = traces[count++];
				trace.Port = thread;
				MachineState machine{};
				trace.Count = known ? Walk(*known, trace.Frames) : ReadState(thread, machine) ? Walk(machine, trace.Frames) : 0;
				thread_identifier_info_data_t identity{};
				mach_msg_type_number_t identityCount = THREAD_IDENTIFIER_INFO_COUNT;
				if (thread_info(thread, THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&identity), &identityCount) == KERN_SUCCESS)
					trace.Id = identity.thread_id;
				if (const pthread_t handle = pthread_from_mach_thread_np(thread))
					pthread_getname_np(handle, trace.Name.data(), trace.Name.size());
			};
			const auto others = [&](thread_t thread)
			{
				return thread != self && thread != state.WatchdogThread;
			};
			for (mach_msg_type_number_t index = 0; index < threadCount; ++index)
				if (others(threads[index]))
					thread_suspend(threads[index]);
			record(crash.Thread, crash.HasState ? &crash.State : nullptr);
			for (mach_msg_type_number_t index = 0; index < threadCount; ++index)
				if (others(threads[index]) && threads[index] != crash.Thread)
					record(threads[index], nullptr);
			for (mach_msg_type_number_t index = 0; index < threadCount; ++index)
			{
				if (others(threads[index]))
					thread_resume(threads[index]);
				mach_port_deallocate(mach_task_self(), threads[index]);
			}
			mach_port_deallocate(mach_task_self(), self);
			if (threads)
				vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads), threadCount * sizeof(thread_t));
			return count;
		}

		std::string FileName(const char* path)
		{
			if (!path)
				return "?";
			const char* slash = std::strrchr(path, '/');
			return slash ? slash + 1 : path;
		}

		// "Samples.dylib+0x1A2B3", or the bare address outside every image.
		std::string Locate(std::uintptr_t address)
		{
			Dl_info info{};
			if (!dladdr(reinterpret_cast<const void*>(address), &info) || !info.dli_fbase)
				return std::format("0x{:X}", address);
			return std::format("{}+0x{:X}", FileName(info.dli_fname), address - reinterpret_cast<std::uintptr_t>(info.dli_fbase));
		}

		std::string Demangle(const char* name)
		{
			int status = 0;
			const std::unique_ptr<char, decltype(&std::free)> demangled(abi::__cxa_demangle(name, nullptr, nullptr, &status), &std::free);
			return status == 0 && demangled ? demangled.get() : name;
		}

		// One frame: its image, address, and the nearest symbol the image names. Below the innermost frame the
		// address is the return address less one, inside the call it follows, so `atos` names the calling line.
		std::string DescribeFrame(std::size_t index, std::uintptr_t returnAddress)
		{
			const std::uintptr_t address = index == 0 ? returnAddress : returnAddress - 1;
			Dl_info info{};
			const bool found = dladdr(reinterpret_cast<const void*>(address), &info) != 0;
			const std::string image = found ? FileName(info.dli_fname) : "???";
			std::string symbol;
			if (found && info.dli_sname && info.dli_saddr)
				symbol = std::format("{} + {}", Demangle(info.dli_sname), address - reinterpret_cast<std::uintptr_t>(info.dli_saddr));
			else
				symbol = Locate(address);
			return std::format("  {:<3} {:<32} 0x{:016X}  {}\n", index, image, address, symbol);
		}

		std::string ImageUuid(const mach_header_64* header)
		{
			auto command = reinterpret_cast<const load_command*>(header + 1);
			for (std::uint32_t index = 0; index < header->ncmds; ++index)
			{
				if (command->cmd == LC_UUID)
				{
					const auto* bytes = reinterpret_cast<const uuid_command*>(command)->uuid;
					return std::format("{:02X}{:02X}{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}",
						bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9], bytes[10],
						bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
				}
				command = reinterpret_cast<const load_command*>(reinterpret_cast<const std::byte*>(command) + command->cmdsize);
			}
			return "no UUID";
		}

		std::string SystemText(const char* name)
		{
			std::array<char, 256> value{};
			std::size_t size = value.size();
			return sysctlbyname(name, value.data(), &size, nullptr, 0) == 0 ? std::string(value.data()) : std::string("unknown");
		}

		// crash.txt: what crashed, every thread's stack and the loaded images, the parts of a crash dump that
		// `atos -o <binary or .dSYM> -l <load address> <address>` needs to show source lines.
		bool WriteStackReport(const std::filesystem::path& path, const HandlerState& state, std::size_t threadCount,
			const Crash& crash)
		{
			std::ofstream file(path, std::ios::binary);
			if (!file)
				return false;
			std::array<char, 4096> executable{};
			std::uint32_t executableSize = executable.size();
			if (_NSGetExecutablePath(executable.data(), &executableSize) != 0)
				executable[0] = '\0';
			file << std::format("Raven crash report\nTime: {:%Y-%m-%d %H:%M:%S} UTC\nProcess: {} ({})\nSystem: macOS {} ({}), {}\n",
				std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()), executable.data(), getpid(),
				SystemText("kern.osproductversion"), SystemText("kern.osversion"), SystemText("hw.machine"));
			file << std::format("Crash: {} ({})\n", crash.Description, crash.Kind);
			file << "Source lines: atos -o <binary or its .dSYM> -l <image load address> <frame address>\n";
			const auto& traces = *state.Traces;
			for (std::size_t index = 0; index < threadCount; ++index)
			{
				const auto& trace = traces[index];
				file << std::format("\nThread {}{}{}{}:\n", trace.Id, index == 0 ? " (crashed)" : "", trace.Name[0] ? " " : "",
					trace.Name.data());
				for (std::size_t frame = 0; frame < trace.Count; ++frame)
					file << DescribeFrame(frame, trace.Frames[frame]);
			}
			file << "\nBinary images (load address, UUID, path):\n";
			for (std::uint32_t index = 0, count = _dyld_image_count(); index < count; ++index)
			{
				const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
				const char* name = _dyld_get_image_name(index);
				if (header && name)
					file << std::format("  0x{:016X}  {}  {}\n", reinterpret_cast<std::uintptr_t>(header), ImageUuid(header), name);
			}
			return static_cast<bool>(file.flush());
		}

		std::filesystem::path WriteReport(HandlerState& state, const Crash& crash)
		{
			const std::size_t threadCount = CaptureThreads(state, crash);
			const auto report = MakeCrashReportFolder(state.Description.Folder);
			const bool written = WriteStackReport(report / "crash.txt", state, threadCount, crash);
			// std::abort's address is inside abort itself; only a faulting instruction's address says where the
			// code failed. crash.txt has the full stack either way.
			const auto at = crash.Raised || !crash.HasState ? std::string() : " at " + Locate(ProgramCounter(crash.State));
			const auto line = std::format("[ERROR] Crash: {} ({}){}. Report: {}{}", crash.Description, crash.Kind, at,
				PathToUtf8(report), written ? "" : " (no stack report could be written)");
			WriteStandardError(line + "\n");
			if (state.Description.WriteLog)
				state.Description.WriteLog(report, line);
			return report;
		}

		// Shows the report folder selected in Finder, ready to drag into a message. `open` is a new process, so
		// nothing of the crashed one is needed beyond this call; a failure only leaves the path the message
		// already showed.
		void OpenReportFolder(const std::filesystem::path& report)
		{
			const auto folder = report.string();
			char program[] = "/usr/bin/open";
			char reveal[] = "-R";
			char* arguments[] = { program, reveal, const_cast<char*>(folder.c_str()), nullptr };
			pid_t process = -1;
			if (posix_spawn(&process, program, nullptr, nullptr, arguments, *_NSGetEnviron()) == 0)
			{
				int status = 0;
				while (waitpid(process, &status, 0) < 0 && errno == EINTR)
				{
				}
			}
		}

		struct CfRelease
		{
			void operator()(CFTypeRef value) const noexcept
			{
				if (value)
					CFRelease(value);
			}
		};

		CFStringRef MakeString(std::string_view text)
		{
			return CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()),
				static_cast<CFIndex>(text.size()), kCFStringEncodingUTF8, false);
		}

		// The player's message (owner decision C3, docs/ReleaseDesign.md), worded as on Windows: where the
		// report is, and one click to its folder, since players send reports themselves (O2) and the folder is
		// hidden under ~/Library. A user notification, unlike an AppKit alert, may be shown from any thread.
		void ShowMessage(const std::filesystem::path& report)
		{
			const auto text = "The game stopped because of an error.\n\nA crash report was saved to:\n" + PathToUtf8(report) +
				"\n\nTo help fix the problem, send that folder to the game's developers.\n\nOpen the folder now?";
			const std::unique_ptr<const void, CfRelease> title(MakeString("Crash report"));
			const std::unique_ptr<const void, CfRelease> message(MakeString(text));
			const std::unique_ptr<const void, CfRelease> yes(MakeString("Yes"));
			const std::unique_ptr<const void, CfRelease> no(MakeString("No"));
			CFOptionFlags response = 0;
			const SInt32 shown = CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr, nullptr,
				static_cast<CFStringRef>(title.get()), static_cast<CFStringRef>(message.get()), static_cast<CFStringRef>(yes.get()),
				static_cast<CFStringRef>(no.get()), nullptr, &response);
			if (shown == 0 && (response & 0x3) == kCFUserNotificationDefaultResponse)
				OpenReportFolder(report);
		}

		void Report(HandlerState& state, const Crash& crash)
		{
			state.ExitCode = 128 + crash.Signal;
			semaphore_signal(state.Started);
			std::filesystem::path report;
			try
			{
				report = WriteReport(state, crash);
			}
			catch (...)
			{
				WriteStandardError("[ERROR] Crash: the crash report could not be written\n");
			}
			semaphore_signal(state.Written);
			try
			{
				if (state.Description.ShowMessage && !report.empty())
					ShowMessage(report);
			}
			catch (...)
			{
				// The report is written; only the message is lost.
			}
			// End at once: no further handlers, no system crash report or dialog.
			_exit(state.ExitCode);
		}

		std::string DescribeAccess(thread_t thread, std::uintptr_t address)
		{
#if defined(__arm64__)
			arm_exception_state64_t exception{};
			mach_msg_type_number_t count = ARM_EXCEPTION_STATE64_COUNT;
			if (thread_get_state(thread, ARM_EXCEPTION_STATE64, reinterpret_cast<thread_state_t>(&exception), &count) == KERN_SUCCESS)
			{
				// The syndrome's exception class: instruction aborts mean executing, data aborts carry the
				// write-not-read bit.
				const std::uint32_t exceptionClass = exception.__esr >> 26;
				if (exceptionClass == 0x20 || exceptionClass == 0x21)
					return std::format("bad memory access executing address 0x{:X}", address);
				if (exceptionClass == 0x24 || exceptionClass == 0x25)
					return std::format("bad memory access {} address 0x{:X}", (exception.__esr & (1u << 6)) ? "writing" : "reading", address);
			}
#elif defined(__x86_64__)
			x86_exception_state64_t exception{};
			mach_msg_type_number_t count = x86_EXCEPTION_STATE64_COUNT;
			if (thread_get_state(thread, x86_EXCEPTION_STATE64, reinterpret_cast<thread_state_t>(&exception), &count) == KERN_SUCCESS)
				return std::format("bad memory access {} address 0x{:X}",
					(exception.__err & 0x10) ? "executing" : (exception.__err & 0x2) ? "writing" : "reading", address);
#endif
			return std::format("bad memory access at address 0x{:X}", address);
		}

		bool IsStackOverflow(thread_t thread, const MachineState& state, std::uintptr_t address)
		{
			const pthread_t handle = pthread_from_mach_thread_np(thread);
			if (!handle)
				return false;
			const auto top = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(handle));
			const auto end = top - pthread_get_stacksize_np(handle);
			const bool nearGuard = address < end + StackEndSlack && address + StackGuardReach >= end;
			return nearGuard || StackPointer(state) < end + StackEndSlack;
		}

		Crash FromException(const ExceptionMessage& message)
		{
			Crash crash;
			crash.Thread = message.Thread.name;
			crash.HasState = ReadState(crash.Thread, crash.State);
			const auto address = message.CodeCount >= 2 ? static_cast<std::uintptr_t>(message.Codes[1]) : 0;
			switch (message.Exception)
			{
			case EXC_BAD_ACCESS:
				// The kernel's own mapping to signals: an unmapped address is SIGSEGV, a protected one SIGBUS.
				crash.Signal = message.CodeCount >= 1 && message.Codes[0] == KERN_INVALID_ADDRESS ? SIGSEGV : SIGBUS;
				crash.Kind = crash.Signal == SIGSEGV ? "EXC_BAD_ACCESS, SIGSEGV" : "EXC_BAD_ACCESS, SIGBUS";
				crash.Description = crash.HasState && IsStackOverflow(crash.Thread, crash.State, address)
					? std::string("stack overflow") : DescribeAccess(crash.Thread, address);
				break;
			case EXC_BAD_INSTRUCTION:
				crash.Signal = SIGILL;
				crash.Kind = "EXC_BAD_INSTRUCTION, SIGILL";
				crash.Description = "illegal instruction";
				break;
			case EXC_ARITHMETIC:
				crash.Signal = SIGFPE;
				crash.Kind = "EXC_ARITHMETIC, SIGFPE";
				crash.Description = "arithmetic error (for example an integer division by zero)";
				break;
			default:
				crash.Signal = SIGTRAP;
				crash.Kind = "EXC_BREAKPOINT, SIGTRAP";
				crash.Description = "trap instruction (for example a failed runtime check)";
				break;
			}
			return crash;
		}

		Crash FromAbort(HandlerState& state, const AbortMessage& message)
		{
			Crash crash;
			crash.Thread = message.Thread;
			crash.State = state.AbortState;
			crash.HasState = true;
			crash.Raised = true;
			crash.Signal = SIGABRT;
			crash.Kind = "SIGABRT";
			crash.Description = state.HasUncaught
				? std::string("C++ exception that nothing caught (") + state.Uncaught.data() + ")"
				: "std::abort or std::terminate (for example an exception leaving a noexcept function, or a pure virtual call)";
			return crash;
		}

		void* RunWriter(void*)
		{
			pthread_setname_np("Raven crash writer");
			auto& state = State();
			for (;;)
			{
				ReceivedMessage message{};
				const kern_return_t received = mach_msg(&message.Header, MACH_RCV_MSG, 0, sizeof(message), state.Port,
					MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
				if (received != KERN_SUCCESS)
				{
					if (received == MACH_RCV_INTERRUPTED)
						continue;
					return nullptr;
				}
				switch (message.Header.msgh_id)
				{
				case StopMessageId:
					return nullptr;
				case MachExceptionRaiseId:
					// A second crash while the first is reported stays blocked in the kernel until the process ends.
					if (!state.Crashing.exchange(true))
						Report(state, FromException(message.Exception));
					break;
				case AbortMessageId:
					Report(state, FromAbort(state, message.Abort));
					break;
				default:
					mach_msg_destroy(&message.Header);
					break;
				}
			}
		}

		// Ends the process if the report is not written in time (an allocator lock held by the crashed thread).
		void* RunWatchdog(void*)
		{
			pthread_setname_np("Raven crash watchdog");
			auto& state = State();
			while (semaphore_wait(state.Started) == KERN_ABORTED)
			{
			}
			if (state.Stop)
				return nullptr;
			const auto deadline = std::chrono::steady_clock::now() + CrashReportTimeout;
			for (;;)
			{
				const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
				if (left.count() <= 0)
					break;
				const mach_timespec_t wait{ static_cast<unsigned>(left.count() / 1000), static_cast<clock_res_t>(left.count() % 1000 * 1'000'000) };
				const kern_return_t result = semaphore_timedwait(state.Written, wait);
				if (result == KERN_SUCCESS)
					return nullptr;
				if (result != KERN_ABORTED)
					break;
			}
			WriteStandardError("[ERROR] Crash: the crash report was not written in time\n");
			_exit(state.ExitCode);
		}

		// Passes the aborting thread's state to the writer and waits for it to end the process. Only
		// async-signal-safe calls: a copy, a Mach message, pause.
		void OnAbort(int, siginfo_t*, void* context)
		{
			auto& state = State();
			if (!state.Crashing.exchange(true))
			{
				state.AbortState = static_cast<ucontext_t*>(context)->uc_mcontext->__ss;
				AbortMessage message{};
				message.Header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
				message.Header.msgh_size = sizeof(message);
				message.Header.msgh_remote_port = state.Port;
				message.Header.msgh_id = AbortMessageId;
				message.Thread = mach_thread_self();
				mach_msg(&message.Header, MACH_SEND_MSG, sizeof(message), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
			}
			for (;;)
				pause();
		}

		// Notes the exception that nothing caught, so the report names it, then lets the C++ runtime's own
		// handler print it and abort.
		void OnTerminate()
		{
			auto& state = State();
			if (const auto exception = std::current_exception())
			{
				const std::type_info* type = abi::__cxa_current_exception_type();
				const auto name = type ? Demangle(type->name()) : std::string("unknown type");
				std::string what;
				try
				{
					std::rethrow_exception(exception);
				}
				catch (const std::exception& error)
				{
					what = error.what();
				}
				catch (...)
				{
				}
				std::snprintf(state.Uncaught.data(), state.Uncaught.size(), "%s%s%s", name.c_str(), what.empty() ? "" : ": ", what.c_str());
				state.HasUncaught = true;
			}
			if (state.PreviousTerminate)
				state.PreviousTerminate();
			std::abort();
		}

		void Release(HandlerState& state) noexcept
		{
			if (state.Port != MACH_PORT_NULL)
			{
				mach_port_deallocate(mach_task_self(), state.Port);
				mach_port_mod_refs(mach_task_self(), state.Port, MACH_PORT_RIGHT_RECEIVE, -1);
				state.Port = MACH_PORT_NULL;
			}
			for (semaphore_t* semaphore : { &state.Started, &state.Written })
				if (*semaphore != MACH_PORT_NULL)
				{
					semaphore_destroy(mach_task_self(), *semaphore);
					*semaphore = MACH_PORT_NULL;
				}
			state.Traces.reset();
		}

		void StopThreads(HandlerState& state) noexcept
		{
			state.Stop = true;
			if (state.WriterRunning)
			{
				mach_msg_header_t message{};
				message.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
				message.msgh_size = sizeof(message);
				message.msgh_remote_port = state.Port;
				message.msgh_id = StopMessageId;
				mach_msg(&message, MACH_SEND_MSG, sizeof(message), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
				pthread_join(state.Writer, nullptr);
				state.WriterRunning = false;
			}
			if (state.WatchdogRunning)
			{
				semaphore_signal(state.Started);
				pthread_join(state.Watchdog, nullptr);
				state.WatchdogRunning = false;
			}
		}

		void Check(kern_return_t result, const char* operation)
		{
			if (result != KERN_SUCCESS)
				throw std::runtime_error(std::format("{} failed: {}", operation, mach_error_string(result)));
		}

		void StartThread(pthread_t& thread, std::size_t stackBytes, void* (*body)(void*), const char* operation)
		{
			pthread_attr_t attributes;
			pthread_attr_init(&attributes);
			pthread_attr_setstacksize(&attributes, stackBytes);
			const int result = pthread_create(&thread, &attributes, body, nullptr);
			pthread_attr_destroy(&attributes);
			if (result != 0)
				throw std::system_error(result, std::generic_category(), operation);
		}

		void Start(HandlerState& state)
		{
			const mach_port_t task = mach_task_self();
			state.Traces = std::make_unique<std::array<ThreadTrace, MaxThreads>>();
			Check(semaphore_create(task, &state.Started, SYNC_POLICY_FIFO, 0), "semaphore_create");
			Check(semaphore_create(task, &state.Written, SYNC_POLICY_FIFO, 0), "semaphore_create");
			Check(mach_port_allocate(task, MACH_PORT_RIGHT_RECEIVE, &state.Port), "mach_port_allocate");
			Check(mach_port_insert_right(task, state.Port, state.Port, MACH_MSG_TYPE_MAKE_SEND), "mach_port_insert_right");
			StartThread(state.Writer, WriterStackBytes, RunWriter, "Crash handler thread");
			state.WriterRunning = true;
			StartThread(state.Watchdog, WatchdogStackBytes, RunWatchdog, "Crash watchdog thread");
			state.WatchdogRunning = true;
			state.WatchdogThread = pthread_mach_thread_np(state.Watchdog);
			// A debugger attached now owns the exception ports and should see the fault itself.
			if (!IsDebuggerAttached())
			{
				state.PreviousCount = EXC_TYPES_COUNT;
				Check(task_get_exception_ports(task, HandledExceptions, state.PreviousMasks.data(), &state.PreviousCount,
					state.PreviousPorts.data(), state.PreviousBehaviors.data(), state.PreviousFlavors.data()), "task_get_exception_ports");
				Check(task_set_exception_ports(task, HandledExceptions, state.Port,
					static_cast<exception_behavior_t>(EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES), THREAD_STATE_NONE), "task_set_exception_ports");
				state.ExceptionPortsSet = true;
			}
		}

		void RestoreExceptionPorts(HandlerState& state) noexcept
		{
			if (!state.ExceptionPortsSet)
				return;
			const mach_port_t task = mach_task_self();
			task_set_exception_ports(task, HandledExceptions, MACH_PORT_NULL, EXCEPTION_DEFAULT, THREAD_STATE_NONE);
			for (mach_msg_type_number_t index = 0; index < state.PreviousCount; ++index)
			{
				task_set_exception_ports(task, state.PreviousMasks[index], state.PreviousPorts[index], state.PreviousBehaviors[index],
					state.PreviousFlavors[index]);
				if (MACH_PORT_VALID(state.PreviousPorts[index]))
					mach_port_deallocate(task, state.PreviousPorts[index]);
			}
			state.PreviousCount = 0;
			state.ExceptionPortsSet = false;
		}
	}

	void InstallCrashHandler(const CrashHandlerDesc& description)
	{
		auto& state = State();
		if (state.Installed)
			throw std::logic_error("A crash handler is already installed");
		state.Description = description;
		state.Stop = false;
		state.Crashing = false;
		state.HasUncaught = false;
		try
		{
			Start(state);
		}
		catch (...)
		{
			RestoreExceptionPorts(state);
			StopThreads(state);
			Release(state);
			throw;
		}
		// std::terminate ends in std::abort on every thread; SIGABRT handlers are process-wide.
		struct sigaction action{};
		action.sa_sigaction = OnAbort;
		action.sa_flags = SA_SIGINFO;
		sigemptyset(&action.sa_mask);
		sigaction(SIGABRT, &action, &state.PreviousAbort);
		state.PreviousTerminate = std::set_terminate(OnTerminate);
		state.Installed = true;
	}

	bool BreakIntoDebugger() noexcept
	{
		if (!IsDebuggerAttached())
			return false;
		__builtin_debugtrap();
		return true;
	}

	void RemoveCrashHandler() noexcept
	{
		auto& state = State();
		if (!state.Installed)
			return;
		std::set_terminate(state.PreviousTerminate);
		sigaction(SIGABRT, &state.PreviousAbort, nullptr);
		RestoreExceptionPorts(state);
		StopThreads(state);
		Release(state);
		state.Installed = false;
	}
}
