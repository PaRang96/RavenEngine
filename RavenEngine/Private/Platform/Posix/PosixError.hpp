#pragma once

#include <cerrno>
#include <system_error>

// The POSIX backends' one way to turn a failed system call into an exception (the counterpart of
// Platform/Windows/Win32Error.hpp).
namespace Raven::Platform
{
	// Throws std::system_error for an errno value, or for a function that returns its error code
	// (posix_spawn), naming the operation that failed.
	[[noreturn]] inline void ThrowPosixError(int code, const char* operation)
	{
		throw std::system_error(code, std::generic_category(), operation);
	}

	// Throws for the calling thread's errno; call it right after the failed call.
	[[noreturn]] inline void ThrowErrno(const char* operation)
	{
		ThrowPosixError(errno, operation);
	}
}
