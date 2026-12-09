#include "Raven/Core/IniFile.hpp"

#include "Raven/Core/PathText.hpp"
#include "Core/DataText.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		constexpr std::string_view Blanks = " \t";

		std::string_view Trim(std::string_view text) noexcept
		{
			const auto first = text.find_first_not_of(Blanks);
			if (first == std::string_view::npos)
				return {};
			const auto last = text.find_last_not_of(Blanks);
			return text.substr(first, last - first + 1);
		}

		bool IsBlank(char character) noexcept
		{
			return character == ' ' || character == '\t';
		}

		// Reads a quoted value starting at `text[start]`, the opening quote. Returns the decoded text and
		// sets `end` past the closing quote; an error message instead when it is malformed.
		std::optional<std::string> ReadQuoted(std::string_view text, std::size_t start, std::size_t& end,
			std::string& error)
		{
			std::string value;
			for (std::size_t index = start + 1; index < text.size(); ++index)
			{
				const char character = text[index];
				if (character == '"')
				{
					end = index + 1;
					return value;
				}
				if (character == '\\')
				{
					if (index + 1 >= text.size() || (text[index + 1] != '"' && text[index + 1] != '\\'))
					{
						error = "a backslash inside quotes must be followed by \" or \\";
						return std::nullopt;
					}
					value += text[++index];
					continue;
				}
				value += character;
			}
			error = "a quoted value has no closing quote";
			return std::nullopt;
		}

		void AppendQuoted(std::string& out, std::string_view value)
		{
			out += '"';
			for (const char character : value)
			{
				if (character == '"' || character == '\\')
					out += '\\';
				out += character;
			}
			out += '"';
		}

		void CheckOneLine(std::string_view value)
		{
			if (value.find_first_of("\r\n") != std::string_view::npos)
				throw DataError("An INI value must fit on one line");
		}

		bool HasEdgeBlank(std::string_view value) noexcept
		{
			return !value.empty() && (IsBlank(value.front()) || IsBlank(value.back()));
		}

		std::string EncodeScalar(std::string_view value)
		{
			CheckOneLine(value);
			if (!HasEdgeBlank(value) && !value.starts_with('"'))
				return std::string(value);
			std::string out;
			AppendQuoted(out, value);
			return out;
		}

		std::string EncodeList(std::span<const std::string> items)
		{
			std::string out;
			for (const auto& item : items)
			{
				CheckOneLine(item);
				if (!out.empty())
					out += ", ";
				if (item.empty() || HasEdgeBlank(item) || item.starts_with('"') || item.find(',') != std::string::npos)
					AppendQuoted(out, item);
				else
					out += item;
			}
			return out;
		}

		std::string FormatDouble(double value)
		{
			if (!std::isfinite(value))
				throw DataError("An INI number must be finite");
			char buffer[32];
			const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
			if (error != std::errc())
				throw DataError("Cannot format an INI number");
			return std::string(buffer, end);
		}
	}

	// The reader and writer of the file format, with access to the lines.
	struct IniDocumentAccess
	{
		static IniDocument Parse(std::string_view text, std::string_view source);

		static const std::vector<IniDocument::Line>& Lines(const IniDocument& document) noexcept
		{
			return document.m_Lines;
		}
	};

	const IniDocument::Line* IniDocument::FindLine(std::string_view section, std::string_view key) const noexcept
	{
		for (const auto& line : m_Lines)
			if (line.Kind == LineKind::Key && line.Section == section && line.Key == key)
				return &line;
		return nullptr;
	}

	void IniDocument::FailValue(const Line& line, std::string_view message) const
	{
		std::string text = "INI: [" + line.Section + "] " + line.Key + ": " + std::string(message);
		throw DataFileError(m_Source, line.Number, line.Number == 0 ? 0 : line.ValueColumn, text);
	}

	bool IniDocument::Has(std::string_view section, std::string_view key) const noexcept
	{
		return FindLine(section, key) != nullptr;
	}

	std::vector<std::string> IniDocument::Sections() const
	{
		std::vector<std::string> sections;
		for (const auto& line : m_Lines)
			if (line.Kind == LineKind::Section)
				sections.push_back(line.Section);
		return sections;
	}

	std::vector<std::string> IniDocument::Keys(std::string_view section) const
	{
		std::vector<std::string> keys;
		for (const auto& line : m_Lines)
			if (line.Kind == LineKind::Key && line.Section == section)
				keys.push_back(line.Key);
		return keys;
	}

	std::optional<std::string> IniDocument::Find(std::string_view section, std::string_view key) const
	{
		const auto* line = FindLine(section, key);
		if (!line)
			return std::nullopt;
		if (!line->Raw.starts_with('"'))
			return line->Raw;
		std::size_t end = 0;
		std::string error;
		auto value = ReadQuoted(line->Raw, 0, end, error);
		if (!value)
			FailValue(*line, error);
		if (end != line->Raw.size())
			FailValue(*line, "only the line's end may follow a closing quote");
		return value;
	}

	std::optional<std::vector<std::string>> IniDocument::FindList(std::string_view section, std::string_view key) const
	{
		const auto* line = FindLine(section, key);
		if (!line)
			return std::nullopt;
		std::vector<std::string> items;
		const std::string_view raw = line->Raw;
		std::size_t index = 0;
		while (index < raw.size())
		{
			while (index < raw.size() && IsBlank(raw[index]))
				++index;
			if (index < raw.size() && raw[index] == '"')
			{
				std::size_t end = 0;
				std::string error;
				auto item = ReadQuoted(raw, index, end, error);
				if (!item)
					FailValue(*line, error);
				items.push_back(std::move(*item));
				index = end;
				while (index < raw.size() && IsBlank(raw[index]))
					++index;
				if (index < raw.size() && raw[index] != ',')
					FailValue(*line, "only a comma may follow a quoted list item");
			}
			else
			{
				const auto comma = std::min(raw.find(',', index), raw.size());
				const auto item = Trim(raw.substr(index, comma - index));
				if (item.empty())
					FailValue(*line, "an empty list item must be written as \"\"");
				items.emplace_back(item);
				index = comma;
			}
			if (index < raw.size())
			{
				++index;
				if (Trim(raw.substr(index)).empty())
					FailValue(*line, "a list must not end with a comma");
			}
		}
		return items;
	}

	std::optional<bool> IniDocument::FindBool(std::string_view section, std::string_view key) const
	{
		const auto value = Find(section, key);
		if (!value)
			return std::nullopt;
		if (*value == "true")
			return true;
		if (*value == "false")
			return false;
		FailValue(*FindLine(section, key), "expects true or false, found \"" + *value + "\"");
	}

	std::optional<std::int64_t> IniDocument::FindInt(std::string_view section, std::string_view key) const
	{
		const auto value = Find(section, key);
		if (!value)
			return std::nullopt;
		std::int64_t number = 0;
		const auto [end, error] = std::from_chars(value->data(), value->data() + value->size(), number);
		if (value->empty() || error != std::errc() || end != value->data() + value->size())
			FailValue(*FindLine(section, key), "expects a whole number, found \"" + *value + "\"");
		return number;
	}

	std::optional<double> IniDocument::FindDouble(std::string_view section, std::string_view key) const
	{
		const auto value = Find(section, key);
		if (!value)
			return std::nullopt;
		double number = 0.0;
		const auto [end, error] = std::from_chars(value->data(), value->data() + value->size(), number);
		if (value->empty() || error != std::errc() || end != value->data() + value->size() || !std::isfinite(number))
			FailValue(*FindLine(section, key), "expects a number, found \"" + *value + "\"");
		return number;
	}

	void IniDocument::SetRaw(std::string_view section, std::string_view key, std::string raw)
	{
		const auto keyText = Trim(key);
		const auto sectionText = Trim(section);
		if (keyText.empty() || keyText != key || key.find('=') != std::string_view::npos ||
			key.starts_with('[') || key.starts_with(';') || key.starts_with('#'))
			throw DataError("\"" + std::string(key) + "\" cannot be an INI key");
		if (sectionText.empty() || sectionText != section || section.find(']') != std::string_view::npos)
			throw DataError("\"" + std::string(section) + "\" cannot be an INI section name");
		CheckOneLine(key);
		CheckOneLine(section);

		Line line;
		line.Text = std::string(key) + " = " + raw;
		line.Kind = LineKind::Key;
		line.Section = section;
		line.Key = key;
		line.Raw = std::move(raw);
		// Trim(line.Text) would drop a blank after "=" when the value is empty.
		if (line.Raw.empty())
			line.Text.pop_back();

		const auto existing = std::find_if(m_Lines.begin(), m_Lines.end(), [&](const Line& candidate)
			{ return candidate.Kind == LineKind::Key && candidate.Section == section && candidate.Key == key; });
		if (existing != m_Lines.end())
		{
			*existing = std::move(line);
			return;
		}

		// After the section's last key, or right after its header.
		std::size_t insertAt = m_Lines.size();
		bool haveSection = false;
		for (std::size_t index = 0; index < m_Lines.size(); ++index)
		{
			const auto& candidate = m_Lines[index];
			if (candidate.Kind == LineKind::Section && candidate.Section == section)
			{
				haveSection = true;
				insertAt = index + 1;
			}
			else if (candidate.Kind == LineKind::Key && candidate.Section == section)
				insertAt = index + 1;
		}
		if (!haveSection)
		{
			if (!m_Lines.empty() && !Trim(m_Lines.back().Text).empty())
				m_Lines.push_back(Line{});
			Line header;
			header.Text = "[" + std::string(section) + "]";
			header.Kind = LineKind::Section;
			header.Section = section;
			m_Lines.push_back(std::move(header));
			insertAt = m_Lines.size();
		}
		m_Lines.insert(m_Lines.begin() + static_cast<std::ptrdiff_t>(insertAt), std::move(line));
	}

	void IniDocument::Set(std::string_view section, std::string_view key, std::string_view value)
	{
		SetRaw(section, key, EncodeScalar(value));
	}

	void IniDocument::SetList(std::string_view section, std::string_view key, std::span<const std::string> items)
	{
		SetRaw(section, key, EncodeList(items));
	}

	void IniDocument::SetBool(std::string_view section, std::string_view key, bool value)
	{
		SetRaw(section, key, value ? "true" : "false");
	}

	void IniDocument::SetInt(std::string_view section, std::string_view key, std::int64_t value)
	{
		SetRaw(section, key, std::to_string(value));
	}

	void IniDocument::SetDouble(std::string_view section, std::string_view key, double value)
	{
		SetRaw(section, key, FormatDouble(value));
	}

	bool IniDocument::Remove(std::string_view section, std::string_view key)
	{
		const auto existing = std::find_if(m_Lines.begin(), m_Lines.end(), [&](const Line& candidate)
			{ return candidate.Kind == LineKind::Key && candidate.Section == section && candidate.Key == key; });
		if (existing == m_Lines.end())
			return false;
		m_Lines.erase(existing);
		return true;
	}

	void IniLayers::Push(IniDocument document)
	{
		m_Layers.push_back(std::move(document));
	}

	IniDocument& IniLayers::User()
	{
		if (m_Layers.empty())
			throw std::logic_error("IniLayers has no user layer");
		return m_Layers.back();
	}

	const IniDocument* IniLayers::FindLayer(std::string_view section, std::string_view key) const noexcept
	{
		for (auto layer = m_Layers.rbegin(); layer != m_Layers.rend(); ++layer)
			if (layer->Has(section, key))
				return &*layer;
		return nullptr;
	}

	const IniDocument* IniLayers::FindBelowUser(std::string_view section, std::string_view key) const noexcept
	{
		for (std::size_t index = m_Layers.size(); index-- > 1;)
			if (m_Layers[index - 1].Has(section, key))
				return &m_Layers[index - 1];
		return nullptr;
	}

	std::optional<std::string> IniLayers::Find(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindLayer(section, key);
		return layer ? layer->Find(section, key) : std::nullopt;
	}

	std::optional<std::vector<std::string>> IniLayers::FindList(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindLayer(section, key);
		return layer ? layer->FindList(section, key) : std::nullopt;
	}

	std::optional<bool> IniLayers::FindBool(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindLayer(section, key);
		return layer ? layer->FindBool(section, key) : std::nullopt;
	}

	std::optional<std::int64_t> IniLayers::FindInt(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindLayer(section, key);
		return layer ? layer->FindInt(section, key) : std::nullopt;
	}

	std::optional<double> IniLayers::FindDouble(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindLayer(section, key);
		return layer ? layer->FindDouble(section, key) : std::nullopt;
	}

	template<typename Value, typename Read, typename Write>
	void IniLayers::SetUserValue(std::string_view section, std::string_view key, const Value& value, Read read, Write write)
	{
		auto& user = User();
		const auto* below = FindBelowUser(section, key);
		if (below && read(*below) == value)
			user.Remove(section, key);
		else
			write(user);
	}

	void IniLayers::SetUser(std::string_view section, std::string_view key, std::string_view value)
	{
		SetUserValue(section, key, std::optional<std::string>(value),
			[&](const IniDocument& layer) { return layer.Find(section, key); },
			[&](IniDocument& layer) { layer.Set(section, key, value); });
	}

	void IniLayers::SetUserList(std::string_view section, std::string_view key, std::span<const std::string> items)
	{
		SetUserValue(section, key, std::optional<std::vector<std::string>>(std::in_place, items.begin(), items.end()),
			[&](const IniDocument& layer) { return layer.FindList(section, key); },
			[&](IniDocument& layer) { layer.SetList(section, key, items); });
	}

	void IniLayers::SetUserBool(std::string_view section, std::string_view key, bool value)
	{
		SetUserValue(section, key, std::optional<bool>(value),
			[&](const IniDocument& layer) { return layer.FindBool(section, key); },
			[&](IniDocument& layer) { layer.SetBool(section, key, value); });
	}

	void IniLayers::SetUserInt(std::string_view section, std::string_view key, std::int64_t value)
	{
		SetUserValue(section, key, std::optional<std::int64_t>(value),
			[&](const IniDocument& layer) { return layer.FindInt(section, key); },
			[&](IniDocument& layer) { layer.SetInt(section, key, value); });
	}

	void IniLayers::SetUserDouble(std::string_view section, std::string_view key, double value)
	{
		SetUserValue(section, key, std::optional<double>(value),
			[&](const IniDocument& layer) { return layer.FindDouble(section, key); },
			[&](IniDocument& layer) { layer.SetDouble(section, key, value); });
	}

	namespace
	{
		[[noreturn]] void FailAt(std::string_view source, std::uint32_t line, std::uint32_t column, const std::string& message)
		{
			throw DataFileError(source, line, column, "INI: " + message);
		}
	}

	IniDocument IniDocumentAccess::Parse(std::string_view text, std::string_view source)
	{
		if (const auto invalid = DataText::FindInvalidUtf8(text); invalid != text.size())
		{
			const auto position = DataText::Locate(text, invalid);
			throw DataFileError(source, position.Line, position.Column, "INI: the file is not UTF-8");
		}
		IniDocument document{ std::string(source) };
		std::size_t offset = text.starts_with(DataText::Bom) ? DataText::Bom.size() : 0;
		std::uint32_t number = 0;
		std::string section;
		while (offset < text.size())
		{
			const auto lineStart = offset;
			const auto lineEnd = std::min(text.find('\n', offset), text.size());
			offset = lineEnd + 1;
			std::string_view lineText = text.substr(lineStart, lineEnd - lineStart);
			if (lineText.ends_with('\r'))
				lineText.remove_suffix(1);
			++number;
			const auto columnAt = [&](std::string_view part)
			{
				return DataText::ColumnOf(text, lineStart, static_cast<std::size_t>(part.data() - text.data()));
			};

			IniDocument::Line line;
			line.Text = lineText;
			line.Number = number;
			const auto trimmed = Trim(lineText);
			if (trimmed.empty() || trimmed.starts_with(';') || trimmed.starts_with('#'))
			{
				document.m_Lines.push_back(std::move(line));
				continue;
			}
			if (trimmed.starts_with('['))
			{
				const auto close = trimmed.find(']');
				if (close == std::string_view::npos)
					FailAt(source, number, columnAt(trimmed), "a section header needs a closing ]");
				if (close + 1 != trimmed.size())
					FailAt(source, number, columnAt(trimmed.substr(close + 1)), "only the line's end may follow ]");
				const auto name = Trim(trimmed.substr(1, close - 1));
				if (name.empty())
					FailAt(source, number, columnAt(trimmed), "a section needs a name");
				for (const auto& existing : document.Sections())
					if (existing == name)
						FailAt(source, number, columnAt(trimmed), "section [" + std::string(name) + "] appears twice; merge them");
				section = name;
				line.Kind = IniDocument::LineKind::Section;
				line.Section = section;
				document.m_Lines.push_back(std::move(line));
				continue;
			}
			const auto equals = trimmed.find('=');
			if (equals == std::string_view::npos)
				FailAt(source, number, columnAt(trimmed), "expected [Section], key = value, or a comment starting with ; or #");
			const auto key = Trim(trimmed.substr(0, equals));
			if (key.empty())
				FailAt(source, number, columnAt(trimmed), "a key needs a name before =");
			if (section.empty())
				FailAt(source, number, columnAt(trimmed), "key \"" + std::string(key) + "\" comes before any [Section]");
			if (document.Has(section, key))
				FailAt(source, number, columnAt(key), "key \"" + std::string(key) + "\" appears twice in [" + section + "]");
			const auto raw = Trim(trimmed.substr(equals + 1));
			line.Kind = IniDocument::LineKind::Key;
			line.Section = section;
			line.Key = key;
			line.Raw = raw;
			line.ValueColumn = raw.empty() ? columnAt(trimmed.substr(equals + 1)) : columnAt(raw);
			document.m_Lines.push_back(std::move(line));
		}
		return document;
	}

	namespace Ini
	{
		IniDocument Parse(std::string_view text, std::string_view source)
		{
			return IniDocumentAccess::Parse(text, source);
		}

		IniDocument ReadFile(const std::filesystem::path& path)
		{
			return Parse(DataText::ReadFile(path), PathToUtf8(path));
		}

		std::string Write(const IniDocument& document)
		{
			std::string out;
			for (const auto& line : IniDocumentAccess::Lines(document))
			{
				out += line.Text;
				out += '\n';
			}
			return out;
		}

		void WriteFile(const std::filesystem::path& path, const IniDocument& document)
		{
			DataText::WriteFile(path, Write(document));
		}
	}
}
