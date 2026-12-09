#pragma once

#include "Raven/Core/DataError.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Raven::DataText
{
	// Shared by the JSON, CSV and INI readers and writers (docs/DataFormats.md, section 5).

	// A designer table of a few hundred MB still loads in seconds; a larger file is a mistake or hostile.
	inline constexpr std::size_t MaxFileBytes = 512ull * 1024 * 1024;
	// Nesting deeper than any authored data; it bounds the recursion that converts a tree.
	inline constexpr std::size_t MaxDepth = 128;

	inline constexpr std::string_view Bom = "\xEF\xBB\xBF";

	// The text of a data file, bytes unchanged.
	std::string ReadFile(const std::filesystem::path& path);
	// Writes atomically, as Files::WriteAtomic does.
	void WriteFile(const std::filesystem::path& path, std::string_view text);

	// The byte offset of the first byte that is not well-formed UTF-8, or text.size() when all is.
	// Rejects overlong forms, surrogates and code points above U+10FFFF.
	std::size_t FindInvalidUtf8(std::string_view text) noexcept;

	// The 1-based line and column of byte `offset`, counting characters as text editors do.
	struct Position
	{
		std::uint32_t Line = 1;
		std::uint32_t Column = 1;
	};
	Position Locate(std::string_view text, std::size_t offset) noexcept;
	// The 1-based column of `offset` within the line that starts at `lineStart`.
	std::uint32_t ColumnOf(std::string_view text, std::size_t lineStart, std::size_t offset) noexcept;
}
