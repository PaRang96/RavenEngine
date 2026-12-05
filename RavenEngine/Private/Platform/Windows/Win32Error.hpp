#pragma once

#include <Windows.h>

#include <system_error>

// The Windows backend's one way to turn a failed system call into an exception.
namespace Raven::Platform
{
	// Throws std::system_error for a Windows error code (a GetLastError value, or an HRESULT cast to DWORD),
	// naming the operation that failed.
	[[noreturn]] inline void ThrowWindowsError(DWORD code, const char* operation)
	{
		throw std::system_error(static_cast<int>(code), std::system_category(), operation);
	}

	// Throws for the calling thread's last error; call it right after the failed call.
	[[noreturn]] inline void ThrowLastError(const char* operation)
	{
		ThrowWindowsError(GetLastError(), operation);
	}
}
