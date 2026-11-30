#pragma once

#include "Raven/Core/Api.hpp"

#include <source_location>
#include <string_view>

namespace Raven
{
	// A failed RAVEN_ASSERT: logs the expression and message as an error, stops in an attached
	// debugger, then ends the process through std::abort, so the crash handler writes a report.
	[[noreturn]] RAVEN_API void FailAssertion(std::string_view expression, std::string_view message,
		std::source_location location = std::source_location::current());
}

// Checks an invariant: something only a bug in engine or game code can break (docs/ReleaseDesign.md,
// R3). Under FD-06's error rule, a broken invariant ends the process; bad data never does, and API
// misuse throws to the caller, so neither is asserted. Builds with NDEBUG (Release) skip the check
// and do not evaluate the condition, so it must have no side effects.
#if defined(NDEBUG)
#define RAVEN_ASSERT(condition, message) static_cast<void>(sizeof(!(condition)))
#else
#define RAVEN_ASSERT(condition, message) \
	(static_cast<bool>(condition) ? static_cast<void>(0) : ::Raven::FailAssertion(#condition, (message)))
#endif
