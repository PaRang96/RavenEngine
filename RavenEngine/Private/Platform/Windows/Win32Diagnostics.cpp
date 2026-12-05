#include "Platform/PlatformDiagnostics.hpp"
#include "Raven/Core/PathText.hpp"
#include "Platform/Windows/Win32Error.hpp"

#include <Windows.h>
#include <DbgHelp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

// The Windows diagnostics area: the crash handler (docs/ReleaseDesign.md, R2) and the debugger break (R3). A crashed
// thread may have almost no stack left (a stack overflow), so it only wakes a writer thread started at install and
// waits; the writer saves the minidump and the log, and shows the player's message. The writer runs in this process
// and allocates (paths, the report folder, MiniDumpWriteDump itself), so a crash inside the allocator with the heap
// lock held stalls it until ReportTimeoutMs ends the process without a report; heap corruption that fails fast
// skips every in-process handler anyway. Only a writer in another process would remove that limit.
namespace Raven::Platform
{
	namespace
	{
		// Crash reports kept in the folder, the new one included.
		constexpr std::size_t KeptReports = 10;
		// How long a crashed thread waits for the report before the process ends anyway. Shortening it waits for a
		// forced crash measured in a full game (job workers, a larger dump, a scanned disk), not only the small R2 probe.
		constexpr DWORD ReportTimeoutMs = 60'000;
		// Report folders tried for one second's time stamp before giving up.
		constexpr int MaxReportNameAttempts = 100;
		// The writer thread's stack: it runs the report on its own stack, never the crashed thread's.
		constexpr SIZE_T WriterStackBytes = 256 * 1024;
		// Exception codes the handler raises itself, so the fatal runtime checks reach the same filter
		// with the stack that called them. Bit 29 marks them as application codes.
		constexpr DWORD AbortCode = 0xE0524101;
		constexpr DWORD PureCallCode = 0xE0524102;
		constexpr DWORD InvalidParameterCode = 0xE0524103;
		// MSVC's code for a thrown C++ exception.
		constexpr DWORD CppExceptionCode = 0xE06D7363;

		struct HandlerState
		{
			CrashHandlerDesc Description;
			bool Installed = false;
			LPTOP_LEVEL_EXCEPTION_FILTER PreviousFilter = nullptr;
			_purecall_handler PreviousPureCall = nullptr;
			_invalid_parameter_handler PreviousInvalidParameter = nullptr;
			_crt_signal_t PreviousAbort = SIG_DFL;
			HANDLE Writer = nullptr;
			// Request wakes the writer; Written follows the files, Finished the player's message.
			HANDLE Request = nullptr;
			HANDLE Written = nullptr;
			HANDLE Finished = nullptr;
			bool Stop = false;
			std::atomic<bool> Crashing = false;
			EXCEPTION_POINTERS* Pointers = nullptr;
			DWORD ThreadId = 0;
		};

		HandlerState& State()
		{
			static HandlerState state;
			return state;
		}

		std::string Describe(const EXCEPTION_RECORD& record)
		{
			switch (record.ExceptionCode)
			{
			case EXCEPTION_ACCESS_VIOLATION:
				if (record.NumberParameters >= 2)
					return std::format("access violation {} address 0x{:X}",
						record.ExceptionInformation[0] == 1 ? "writing" : record.ExceptionInformation[0] == 8 ? "executing" : "reading",
						record.ExceptionInformation[1]);
				return "access violation";
			case EXCEPTION_STACK_OVERFLOW:
				return "stack overflow";
			case EXCEPTION_INT_DIVIDE_BY_ZERO:
				return "integer division by zero";
			case EXCEPTION_ILLEGAL_INSTRUCTION:
				return "illegal instruction";
			case CppExceptionCode:
				return "C++ exception that nothing caught";
			case AbortCode:
				return "std::abort or std::terminate (for example an exception leaving a noexcept function or a thread)";
			case PureCallCode:
				return "pure virtual function call";
			case InvalidParameterCode:
				return "invalid argument to a C runtime function";
			default:
				return "unhandled exception";
			}
		}

		// "RavenCore.dll+0x1A2B3", or the bare address outside every module.
		std::string Locate(const void* address)
		{
			HMODULE module = nullptr;
			if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				static_cast<LPCWSTR>(address), &module))
				return std::format("0x{:X}", reinterpret_cast<std::uintptr_t>(address));
			wchar_t name[MAX_PATH]{};
			const DWORD length = GetModuleFileNameW(module, name, MAX_PATH);
			const auto file = PathToUtf8(std::filesystem::path(std::wstring(name, length)).filename());
			return std::format("{}+0x{:X}", file,
				reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(module));
		}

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

		std::filesystem::path MakeReportFolder(const std::filesystem::path& folder)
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

		bool WriteDump(const std::filesystem::path& path, EXCEPTION_POINTERS* pointers, DWORD threadId)
		{
			const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return false;
			MINIDUMP_EXCEPTION_INFORMATION exception{ threadId, pointers, FALSE };
			// Stacks, the memory they point to, thread and module lists: a few megabytes, enough for
			// call stacks with locals, without the whole heap.
			const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory |
				MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
			const BOOL written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr, nullptr);
			CloseHandle(file);
			return written != FALSE;
		}

		void WriteStandardError(std::string_view text)
		{
			const HANDLE output = GetStdHandle(STD_ERROR_HANDLE);
			DWORD written = 0;
			if (output && output != INVALID_HANDLE_VALUE)
				WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
		}

		std::filesystem::path WriteReport(HandlerState& state)
		{
			const auto& record = *state.Pointers->ExceptionRecord;
			const auto report = MakeReportFolder(state.Description.Folder);
			const bool dumped = WriteDump(report / "crash.dmp", state.Pointers, state.ThreadId);
			// A raised exception's address is RaiseException itself; only a processor fault's address says
			// where the code failed. The dump has the full stack either way.
			const bool raised = (record.ExceptionCode & 0xE0000000) == 0xE0000000;
			const auto line = std::format("[ERROR] Crash: {} (exception 0x{:08X}){}. Report: {}{}", Describe(record),
				record.ExceptionCode, raised ? "" : " at " + Locate(record.ExceptionAddress), PathToUtf8(report),
				dumped ? "" : " (no dump could be written)");
			WriteStandardError(line + "\n");
			if (state.Description.WriteLog)
				state.Description.WriteLog(report, line);
			return report;
		}

		// Shows the report folder selected in File Explorer, ready to drag into a message. Explorer is a
		// new process, so nothing of the crashed one is needed beyond this call; a failure only leaves
		// the path the message already showed.
		void OpenReportFolder(const std::filesystem::path& report)
		{
			wchar_t windows[MAX_PATH]{};
			const UINT length = GetWindowsDirectoryW(windows, MAX_PATH);
			if (length == 0 || length >= MAX_PATH)
				return;
			const auto explorer = std::filesystem::path(std::wstring(windows, length)) / L"explorer.exe";
			auto command = L"\"" + explorer.wstring() + L"\" /select,\"" + report.wstring() + L"\"";
			STARTUPINFOW startup{ .cb = sizeof(STARTUPINFOW) };
			PROCESS_INFORMATION process{};
			if (CreateProcessW(explorer.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
			{
				CloseHandle(process.hThread);
				CloseHandle(process.hProcess);
			}
		}

		// The player's message (owner decision C3, docs/ReleaseDesign.md): where the report is, and one
		// click to its folder, since players send reports themselves (O2) and the folder is hidden.
		void ShowMessage(std::filesystem::path report)
		{
			// Explorer's /select needs backslashes throughout; a folder given with forward slashes mixes both.
			report = report.lexically_normal().make_preferred();
			const auto text = L"The game stopped because of an error.\n\nA crash report was saved to:\n" + report.wstring() +
				L"\n\nTo help fix the problem, send that folder to the game's developers.\n\nOpen the folder now?";
			if (MessageBoxW(nullptr, text.c_str(), L"Crash report", MB_YESNO | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND) == IDYES)
				OpenReportFolder(report);
		}

		DWORD WINAPI RunWriter(void*)
		{
			auto& state = State();
			WaitForSingleObject(state.Request, INFINITE);
			if (state.Stop)
				return 0;
			std::filesystem::path report;
			try
			{
				report = WriteReport(state);
			}
			catch (...)
			{
				WriteStandardError("[ERROR] Crash: the crash report could not be written\n");
			}
			SetEvent(state.Written);
			try
			{
				if (state.Description.ShowMessage && !report.empty())
					ShowMessage(report);
			}
			catch (...)
			{
				// The report is written; only the message is lost.
			}
			SetEvent(state.Finished);
			return 0;
		}

		LONG WINAPI Filter(EXCEPTION_POINTERS* pointers)
		{
			auto& state = State();
			// A second crash while the first is reported (another thread, or the writer itself) waits for it.
			if (!state.Crashing.exchange(true))
			{
				state.Pointers = pointers;
				state.ThreadId = GetCurrentThreadId();
				SetEvent(state.Request);
				if (WaitForSingleObject(state.Written, ReportTimeoutMs) == WAIT_OBJECT_0)
					WaitForSingleObject(state.Finished, INFINITE);
			}
			else if (GetCurrentThreadId() != GetThreadId(state.Writer))
				WaitForSingleObject(state.Finished, ReportTimeoutMs);
			// End at once: no further handlers, no Windows Error Reporting dialog.
			TerminateProcess(GetCurrentProcess(), pointers->ExceptionRecord->ExceptionCode);
			return EXCEPTION_EXECUTE_HANDLER;
		}

		void OnAbort(int)
		{
			RaiseException(AbortCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
		}

		void OnPureCall()
		{
			RaiseException(PureCallCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
		}

		void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, std::uintptr_t)
		{
			RaiseException(InvalidParameterCode, EXCEPTION_NONCONTINUABLE, 0, nullptr);
		}

		void CloseEvents(HandlerState& state) noexcept
		{
			for (HANDLE* handle : { &state.Request, &state.Written, &state.Finished, &state.Writer })
				if (*handle)
				{
					CloseHandle(*handle);
					*handle = nullptr;
				}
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
		state.Request = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		state.Written = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		state.Finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (state.Request && state.Written && state.Finished)
			state.Writer = CreateThread(nullptr, WriterStackBytes, RunWriter, nullptr, 0, nullptr);
		if (!state.Writer)
		{
			CloseEvents(state);
			ThrowLastError("Crash handler thread");
		}
		state.PreviousFilter = SetUnhandledExceptionFilter(Filter);
		// std::terminate ends in std::abort on every thread; SIGABRT handlers are process-wide.
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		state.PreviousAbort = std::signal(SIGABRT, OnAbort);
		state.PreviousPureCall = _set_purecall_handler(OnPureCall);
		state.PreviousInvalidParameter = _set_invalid_parameter_handler(OnInvalidParameter);
		state.Installed = true;
	}

	bool BreakIntoDebugger() noexcept
	{
		if (!IsDebuggerPresent())
			return false;
		__debugbreak();
		return true;
	}

	void RemoveCrashHandler() noexcept
	{
		auto& state = State();
		if (!state.Installed)
			return;
		SetUnhandledExceptionFilter(state.PreviousFilter);
		std::signal(SIGABRT, state.PreviousAbort);
		_set_purecall_handler(state.PreviousPureCall);
		_set_invalid_parameter_handler(state.PreviousInvalidParameter);
		_set_abort_behavior(_WRITE_ABORT_MSG | _CALL_REPORTFAULT, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		state.Stop = true;
		SetEvent(state.Request);
		WaitForSingleObject(state.Writer, INFINITE);
		CloseEvents(state);
		state.Installed = false;
	}
}
