#pragma once

#include "Raven/Core/Api.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Raven
{
	// A data or capacity error that escapes to a host stage (docs/DataModelDesign.md, FD-06): bad
	// authored or game-written values, missing content, or a full table. Every stage boundary
	// recovers it, including Render, which recovers nothing else. Engine API misuse stays a
	// std::logic_error and ends the process. Existing std::logic_error-family throws of data
	// conditions are converted when their code is next touched.
	class RAVEN_EXCEPTION DataError : public std::runtime_error
	{
	public:
		using std::runtime_error::runtime_error;
	};

	// A mistake in a data file (JSON, CSV, INI; docs/DataFormats.md): names the file and, when the
	// reader knows it, the line and column, counted from 1 in characters as text editors count them.
	// Line 0 means the position is unknown; the message then names the place another way, such as a
	// JSON path.
	class RAVEN_EXCEPTION DataFileError : public DataError
	{
	public:
		DataFileError(std::string_view file, std::uint32_t line, std::uint32_t column, std::string_view message)
			: DataError(Describe(file, line, column, message)), m_File(file), m_Line(line), m_Column(column)
		{
		}

		const std::string& File() const noexcept { return m_File; }
		std::uint32_t Line() const noexcept { return m_Line; }
		std::uint32_t Column() const noexcept { return m_Column; }

	private:
		static std::string Describe(std::string_view file, std::uint32_t line, std::uint32_t column,
			std::string_view message)
		{
			std::string text(file);
			if (line != 0)
				text += "(" + std::to_string(line) + "," + std::to_string(column) + ")";
			text += ": ";
			text += message;
			return text;
		}

		std::string m_File;
		std::uint32_t m_Line = 0;
		std::uint32_t m_Column = 0;
	};
}
