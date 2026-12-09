#include "Raven/Core/CsvTable.hpp"

#include "Raven/Core/PathText.hpp"
#include "Core/DataText.hpp"

#include <charconv>
#include <cmath>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		constexpr std::string_view SaveAdvice = "save it from Excel as \"CSV UTF-8 (Comma delimited)\"";

		std::string Quoted(std::string_view text)
		{
			return "\"" + std::string(text) + "\"";
		}

		struct ParsedCell
		{
			std::string Text;
			std::uint32_t Line = 0;
			std::uint32_t Column = 0;
		};

		// Reads records of RFC 4180 fields, tracking each field's line and column.
		class Parser
		{
		public:
			Parser(std::string_view text, std::string_view source) : m_Text(text), m_Source(source)
			{
				if (m_Text.starts_with(DataText::Bom))
					m_Offset = m_LineStart = DataText::Bom.size();
			}

			bool AtEnd() const noexcept { return m_Offset >= m_Text.size(); }
			std::uint32_t Line() const noexcept { return m_Line; }

			// Fills `cells` with the next record; empty for an empty line.
			void ReadRecord(std::vector<ParsedCell>& cells)
			{
				cells.clear();
				if (AtLineBreak())
				{
					SkipLineBreak();
					return;
				}
				while (true)
				{
					cells.push_back(ReadField());
					if (AtEnd())
						return;
					if (m_Text[m_Offset] == ',')
					{
						++m_Offset;
						continue;
					}
					SkipLineBreak();
					return;
				}
			}

			[[noreturn]] void Fail(std::uint32_t line, std::uint32_t column, std::string_view message) const
			{
				throw DataFileError(m_Source, line, column, "CSV: " + std::string(message));
			}

		private:
			bool AtLineBreak() const noexcept
			{
				return !AtEnd() && (m_Text[m_Offset] == '\n' ||
					(m_Text[m_Offset] == '\r' && m_Offset + 1 < m_Text.size() && m_Text[m_Offset + 1] == '\n'));
			}

			void SkipLineBreak() noexcept
			{
				m_Offset += m_Text[m_Offset] == '\r' ? 2 : 1;
				NewLine(m_Offset);
			}

			void NewLine(std::size_t start) noexcept
			{
				++m_Line;
				m_LineStart = start;
			}

			// Counts on from the previous field of the same line, so a long line costs one pass.
			std::uint32_t ColumnAt(std::size_t offset) noexcept
			{
				if (m_ColumnOffset < m_LineStart || m_ColumnOffset > offset)
				{
					m_ColumnOffset = m_LineStart;
					m_Column = 1;
				}
				m_Column += DataText::ColumnOf(m_Text, m_ColumnOffset, offset) - 1;
				m_ColumnOffset = offset;
				return m_Column;
			}

			ParsedCell ReadField()
			{
				ParsedCell cell{ {}, m_Line, ColumnAt(m_Offset) };
				if (AtEnd() || m_Text[m_Offset] != '"')
				{
					const auto start = m_Offset;
					while (!AtEnd() && m_Text[m_Offset] != ',' && !AtLineBreak())
						++m_Offset;
					cell.Text.assign(m_Text.substr(start, m_Offset - start));
					return cell;
				}
				++m_Offset;
				while (true)
				{
					if (AtEnd())
						Fail(cell.Line, cell.Column, "a quoted cell has no closing quote");
					const char character = m_Text[m_Offset++];
					if (character == '"')
					{
						if (!AtEnd() && m_Text[m_Offset] == '"')
						{
							cell.Text += '"';
							++m_Offset;
							continue;
						}
						if (!AtEnd() && m_Text[m_Offset] != ',' && !AtLineBreak())
							Fail(m_Line, ColumnAt(m_Offset - 1), "a quote inside a quoted cell must be doubled (\"\")");
						return cell;
					}
					cell.Text += character;
					if (character == '\n')
						NewLine(m_Offset);
				}
			}

			std::string_view m_Text;
			std::string_view m_Source;
			std::size_t m_Offset = 0;
			std::size_t m_LineStart = 0;
			std::uint32_t m_Line = 1;
			std::size_t m_ColumnOffset = 0;
			std::uint32_t m_Column = 1;
		};

	}

	// Fills a table with parsed cells and their positions.
	struct CsvTableAccess
	{
		static void SetHeaderPosition(CsvTable& table, const ParsedCell& cell)
		{
			table.m_HeaderPosition = { cell.Line, cell.Column };
		}

		static void AddParsedRow(CsvTable& table, std::vector<ParsedCell>& record)
		{
			for (auto& cell : record)
			{
				table.m_Positions.push_back({ cell.Line, cell.Column });
				table.m_Cells.push_back(std::move(cell.Text));
			}
		}
	};

	namespace
	{
		bool NeedsQuotes(std::string_view text, bool onlyColumn) noexcept
		{
			// A lone empty cell would be an empty line, which readers skip.
			return text.find_first_of(",\"\r\n") != std::string_view::npos || (onlyColumn && text.empty());
		}

		void AppendCell(std::string& out, std::string_view text, bool onlyColumn)
		{
			if (!NeedsQuotes(text, onlyColumn))
			{
				out += text;
				return;
			}
			out += '"';
			for (const char character : text)
			{
				if (character == '"')
					out += '"';
				out += character;
			}
			out += '"';
		}
	}

	CsvTable::CsvTable(std::vector<std::string> columns, std::string source)
		: m_Source(std::move(source)), m_Columns(std::move(columns))
	{
		for (std::size_t index = 0; index < m_Columns.size(); ++index)
		{
			if (m_Columns[index].empty())
				throw DataError("CSV column " + std::to_string(index + 1) + " has no name");
			for (std::size_t other = 0; other < index; ++other)
				if (m_Columns[other] == m_Columns[index])
					throw DataError("CSV column " + Quoted(m_Columns[index]) + " appears twice");
		}
	}

	std::optional<std::size_t> CsvTable::FindColumn(std::string_view name) const noexcept
	{
		for (std::size_t index = 0; index < m_Columns.size(); ++index)
			if (m_Columns[index] == name)
				return index;
		return std::nullopt;
	}

	std::size_t CsvTable::Column(std::string_view name) const
	{
		if (const auto index = FindColumn(name))
			return *index;
		throw DataFileError(m_Source, m_HeaderPosition.Line, m_HeaderPosition.Column,
			"CSV: the header has no column " + Quoted(name));
	}

	const std::string& CsvTable::Cell(std::size_t row, std::size_t column) const
	{
		if (column >= m_Columns.size() || row >= RowCount())
			throw std::out_of_range("CSV cell outside the table");
		return m_Cells[row * m_Columns.size() + column];
	}

	void CsvTable::FailCell(std::size_t row, std::size_t column, std::string_view expected) const
	{
		const auto index = row * m_Columns.size() + column;
		const auto position = index < m_Positions.size() ? m_Positions[index] : CellPosition{};
		std::string message = "CSV: column " + Quoted(m_Columns[column]) + " expects " + std::string(expected) +
			", found " + Quoted(m_Cells[index]);
		if (position.Line == 0)
			message += " (row " + std::to_string(row + 1) + ")";
		throw DataFileError(m_Source, position.Line, position.Column, message);
	}

	std::int64_t CsvTable::CellInt(std::size_t row, std::size_t column) const
	{
		const auto& text = Cell(row, column);
		std::int64_t value = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (text.empty() || error != std::errc() || end != text.data() + text.size())
			FailCell(row, column, "a whole number");
		return value;
	}

	double CsvTable::CellDouble(std::size_t row, std::size_t column) const
	{
		const auto& text = Cell(row, column);
		double value = 0.0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
		if (text.empty() || error != std::errc() || end != text.data() + text.size() || !std::isfinite(value))
			FailCell(row, column, "a number");
		return value;
	}

	void CsvTable::AddRow(std::vector<std::string> cells)
	{
		if (cells.size() != m_Columns.size())
			throw DataError("A CSV row has " + std::to_string(cells.size()) + " cells; the table has " +
				std::to_string(m_Columns.size()) + " columns");
		for (auto& cell : cells)
			m_Cells.push_back(std::move(cell));
		if (!m_Positions.empty())
			m_Positions.resize(m_Cells.size());
	}

	void CsvTable::SetCell(std::size_t row, std::size_t column, std::string text)
	{
		if (column >= m_Columns.size() || row >= RowCount())
			throw std::out_of_range("CSV cell outside the table");
		m_Cells[row * m_Columns.size() + column] = std::move(text);
	}

	namespace Csv
	{
		CsvTable Parse(std::string_view text, std::string_view source)
		{
			if (const auto invalid = DataText::FindInvalidUtf8(text); invalid != text.size())
			{
				const auto position = DataText::Locate(text, invalid);
				throw DataFileError(source, position.Line, position.Column,
					"CSV: the file is not UTF-8; " + std::string(SaveAdvice));
			}
			Parser parser(text, source);
			std::vector<ParsedCell> header;
			while (header.empty() && !parser.AtEnd())
				parser.ReadRecord(header);
			if (header.empty())
				throw DataFileError(source, 0, 0, "CSV: the file is empty; its first row must name the columns");

			std::vector<std::string> names;
			names.reserve(header.size());
			for (const auto& cell : header)
			{
				if (cell.Text.empty())
					parser.Fail(cell.Line, cell.Column, "a column has no name");
				for (const auto& name : names)
					if (name == cell.Text)
						parser.Fail(cell.Line, cell.Column, "column " + Quoted(cell.Text) + " appears twice");
				names.push_back(cell.Text);
			}

			CsvTable table(std::move(names), std::string(source));
			CsvTableAccess::SetHeaderPosition(table, header.front());
			std::vector<ParsedCell> record;
			while (!parser.AtEnd())
			{
				const auto line = parser.Line();
				parser.ReadRecord(record);
				if (record.empty())
					continue;
				if (record.size() != header.size())
					parser.Fail(line, 1, "the row has " + std::to_string(record.size()) + " cells; the header has " +
						std::to_string(header.size()) + " columns");
				CsvTableAccess::AddParsedRow(table, record);
			}
			return table;
		}

		CsvTable ReadFile(const std::filesystem::path& path)
		{
			return Parse(DataText::ReadFile(path), PathToUtf8(path));
		}

		std::string Write(const CsvTable& table)
		{
			std::string out(DataText::Bom);
			const auto columns = table.Columns();
			const bool onlyColumn = columns.size() == 1;
			const auto appendRow = [&](auto&& cellAt)
			{
				for (std::size_t column = 0; column < columns.size(); ++column)
				{
					if (column != 0)
						out += ',';
					AppendCell(out, cellAt(column), onlyColumn);
				}
				out += "\r\n";
			};
			appendRow([&](std::size_t column) -> std::string_view { return columns[column]; });
			for (std::size_t row = 0; row < table.RowCount(); ++row)
				appendRow([&](std::size_t column) -> std::string_view { return table.Cell(row, column); });
			return out;
		}

		void WriteFile(const std::filesystem::path& path, const CsvTable& table)
		{
			DataText::WriteFile(path, Write(table));
		}
	}
}
