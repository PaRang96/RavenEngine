#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Core/DataValue.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace Raven::Json
{
	// Standard JSON only (RFC 8259; docs/DataFormats.md, DF-3): no comments, no trailing commas. A
	// leading byte-order mark is skipped, as the standard allows. Text must be UTF-8. Duplicate keys
	// are an error, since a reader could keep either. Mistakes throw DataFileError: syntax errors
	// carry the line and column, and errors found after parsing name the value's path ("/items/3").
	// `source` names the text in errors, usually its file.
	RAVEN_API DataValue Parse(std::string_view text, std::string_view source);
	RAVEN_API DataValue ReadFile(const std::filesystem::path& path);

	// Deterministic output: keys in the tree's order, the shortest text that reads back to the same
	// double, four-space indents, LF line endings, a final newline, UTF-8 without escapes. NaN and
	// infinities have no JSON form and throw DataError.
	// File format; never change without a reader that still accepts older files.
	RAVEN_API std::string Write(const DataValue& value);
	// Writes atomically (Files::WriteAtomic).
	RAVEN_API void WriteFile(const std::filesystem::path& path, const DataValue& value);
}
