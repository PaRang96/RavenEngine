#pragma once

#include "Raven/Core/Api.hpp"

#include <source_location>
#include <string>
#include <string_view>

namespace Raven
{
	enum class LogLevel
	{
		Info, Warning, Error,
	};

	// Any thread may log, except the audio callback (it formats and allocates). While the host's log session
	// lives (Core/LogSession.hpp), Log only queues the line and returns; without one it writes to the console itself.
	RAVEN_API void Log(
		LogLevel level,
		std::string_view message,
		std::source_location location = std::source_location::current());
}
