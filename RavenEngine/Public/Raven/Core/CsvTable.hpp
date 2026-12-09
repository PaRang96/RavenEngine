#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Core/DataError.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	// A table of a CSV file (docs/DataFormats.md, DF-4): the first row names the columns, and every
	// other row has one text cell per column. Cells stay text until read as numbers, so "007" or a long
	// ID never changes the way a spreadsheet's display changes it. Number reads of a table read from a
	// file throw DataFileError at the cell's line and column.
	class CsvTable
	{
	public:
		CsvTable() = default;
		// Column names are unique and not empty (DataError otherwise).
		RAVEN_API explicit CsvTable(std::vector<std::string> columns, std::string source = {});

		std::span<const std::string> Columns() const noexcept { return m_Columns; }
		std::size_t RowCount() const noexcept { return m_Columns.empty() ? 0 : m_Cells.size() / m_Columns.size(); }
		// The file or other name used in errors.
		const std::string& Source() const noexcept { return m_Source; }

		RAVEN_API std::optional<std::size_t> FindColumn(std::string_view name) const noexcept;
		// Throws DataFileError naming the file when the column is missing.
		RAVEN_API std::size_t Column(std::string_view name) const;

		// Throws std::out_of_range for a cell outside the table.
		RAVEN_API const std::string& Cell(std::size_t row, std::size_t column) const;
		RAVEN_API std::int64_t CellInt(std::size_t row, std::size_t column) const;
		// Accepts the C locale's form ("1.5", "-2e3"), never a decimal comma.
		RAVEN_API double CellDouble(std::size_t row, std::size_t column) const;

		// One cell per column (DataError otherwise).
		RAVEN_API void AddRow(std::vector<std::string> cells);
		RAVEN_API void SetCell(std::size_t row, std::size_t column, std::string text);

	private:
		friend struct CsvTableAccess;

		struct CellPosition
		{
			std::uint32_t Line = 0;
			std::uint32_t Column = 0;
		};

		[[noreturn]] void FailCell(std::size_t row, std::size_t column, std::string_view expected) const;

		std::string m_Source;
		std::vector<std::string> m_Columns;
		// Row-major, header excluded.
		std::vector<std::string> m_Cells;
		// Parallel to m_Cells for a table read from text; empty for one built in code.
		std::vector<CellPosition> m_Positions;
		CellPosition m_HeaderPosition;
	};

	namespace Csv
	{
		// Excel's "CSV UTF-8 (Comma delimited)" exactly (DF-4): comma separators, RFC 4180 quoting with
		// line breaks and doubled quotes inside quotes, CRLF or LF, with or without a byte-order mark.
		// Text that is not UTF-8 throws DataFileError asking for that save type. Empty lines are skipped.
		RAVEN_API CsvTable Parse(std::string_view text, std::string_view source);
		RAVEN_API CsvTable ReadFile(const std::filesystem::path& path);

		// The same dialect: a byte-order mark so spreadsheets open it as UTF-8, CRLF line endings, and
		// quotes only around cells holding a comma, a quote or a line break.
		// File format; never change without a reader that still accepts older files.
		RAVEN_API std::string Write(const CsvTable& table);
		RAVEN_API void WriteFile(const std::filesystem::path& path, const CsvTable& table);
	}
}
