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

		// The prefix that marks a list edit, file format; never change.
		std::string_view EditPrefix(IniListEdit edit) noexcept
		{
			return edit == IniListEdit::Add ? "+" : "-";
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

	const IniDocument::Line* IniDocument::FindLine(std::string_view section, std::string_view key, LineKind kind) const noexcept
	{
		for (const auto& line : m_Lines)
			if (line.Kind == kind && line.Section == section && line.Key == key)
				return &line;
		return nullptr;
	}

	void IniDocument::FailValue(const Line& line, std::string_view message) const
	{
		const std::string_view prefix = line.Kind == LineKind::ListAdd ? "+" : line.Kind == LineKind::ListRemove ? "-" : "";
		std::string text = "INI: [" + line.Section + "] " + std::string(prefix) + line.Key + ": " + std::string(message);
		throw DataFileError(m_Source, line.Number, line.Number == 0 ? 0 : line.ValueColumn, text);
	}

	bool IniDocument::Has(std::string_view section, std::string_view key) const noexcept
	{
		return FindLine(section, key) != nullptr;
	}

	bool IniDocument::HasListEdits(std::string_view section, std::string_view key) const noexcept
	{
		return FindLine(section, key, LineKind::ListAdd) || FindLine(section, key, LineKind::ListRemove);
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
			if ((line.Kind == LineKind::Key || line.Kind == LineKind::ListAdd || line.Kind == LineKind::ListRemove) &&
				line.Section == section && std::find(keys.begin(), keys.end(), line.Key) == keys.end())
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
		return DecodeList(*line);
	}

	std::vector<std::pair<IniListEdit, std::vector<std::string>>> IniDocument::ListEdits(std::string_view section,
		std::string_view key) const
	{
		std::vector<std::pair<IniListEdit, std::vector<std::string>>> edits;
		for (const auto& line : m_Lines)
			if ((line.Kind == LineKind::ListAdd || line.Kind == LineKind::ListRemove) && line.Section == section &&
				line.Key == key)
				edits.emplace_back(line.Kind == LineKind::ListAdd ? IniListEdit::Add : IniListEdit::Remove, DecodeList(line));
		return edits;
	}

	std::vector<std::string> IniDocument::DecodeList(const Line& listLine) const
	{
		const auto* line = &listLine;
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

	void IniDocument::SetRaw(std::string_view section, std::string_view key, LineKind kind, std::string raw)
	{
		const auto keyText = Trim(key);
		const auto sectionText = Trim(section);
		if (keyText.empty() || keyText != key || key.find('=') != std::string_view::npos ||
			key.starts_with('[') || key.starts_with(';') || key.starts_with('#') || key.starts_with('+') ||
			key.starts_with('-'))
			throw DataError("\"" + std::string(key) + "\" cannot be an INI key");
		if (sectionText.empty() || sectionText != section || section.find(']') != std::string_view::npos)
			throw DataError("\"" + std::string(section) + "\" cannot be an INI section name");
		CheckOneLine(key);
		CheckOneLine(section);

		// A key is either set or edited with + and -, never both (the class comment).
		if (kind == LineKind::Key)
		{
			RemoveLines(section, key, LineKind::ListAdd);
			RemoveLines(section, key, LineKind::ListRemove);
		}
		else
			RemoveLines(section, key, LineKind::Key);

		const std::string_view prefix = kind == LineKind::ListAdd ? EditPrefix(IniListEdit::Add) :
			kind == LineKind::ListRemove ? EditPrefix(IniListEdit::Remove) : "";
		Line line;
		line.Text = std::string(prefix) + std::string(key) + " = " + raw;
		line.Kind = kind;
		line.Section = section;
		line.Key = key;
		line.Raw = std::move(raw);
		// Trim(line.Text) would drop a blank after "=" when the value is empty.
		if (line.Raw.empty())
			line.Text.pop_back();

		const auto existing = std::find_if(m_Lines.begin(), m_Lines.end(), [&](const Line& candidate)
			{ return candidate.Kind == kind && candidate.Section == section && candidate.Key == key; });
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
			else if (candidate.Kind != LineKind::Other && candidate.Kind != LineKind::Section &&
				candidate.Section == section)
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
		SetRaw(section, key, LineKind::Key, EncodeScalar(value));
	}

	void IniDocument::SetList(std::string_view section, std::string_view key, std::span<const std::string> items)
	{
		SetRaw(section, key, LineKind::Key, EncodeList(items));
	}

	void IniDocument::SetBool(std::string_view section, std::string_view key, bool value)
	{
		SetRaw(section, key, LineKind::Key, value ? "true" : "false");
	}

	void IniDocument::SetInt(std::string_view section, std::string_view key, std::int64_t value)
	{
		SetRaw(section, key, LineKind::Key, std::to_string(value));
	}

	void IniDocument::SetDouble(std::string_view section, std::string_view key, double value)
	{
		SetRaw(section, key, LineKind::Key, FormatDouble(value));
	}

	void IniDocument::SetListEdit(std::string_view section, std::string_view key, IniListEdit edit,
		std::span<const std::string> items)
	{
		SetRaw(section, key, edit == IniListEdit::Add ? LineKind::ListAdd : LineKind::ListRemove, EncodeList(items));
	}

	bool IniDocument::RemoveListEdit(std::string_view section, std::string_view key, IniListEdit edit)
	{
		return RemoveLines(section, key, edit == IniListEdit::Add ? LineKind::ListAdd : LineKind::ListRemove);
	}

	bool IniDocument::RemoveLines(std::string_view section, std::string_view key, LineKind kind)
	{
		const auto removed = std::erase_if(m_Lines, [&](const Line& candidate)
			{ return candidate.Kind == kind && candidate.Section == section && candidate.Key == key; });
		return removed != 0;
	}

	bool IniDocument::Remove(std::string_view section, std::string_view key)
	{
		const bool set = RemoveLines(section, key, LineKind::Key);
		const bool added = RemoveLines(section, key, LineKind::ListAdd);
		const bool removed = RemoveLines(section, key, LineKind::ListRemove);
		return set || added || removed;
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
			if (layer->Has(section, key) || layer->HasListEdits(section, key))
				return &*layer;
		return nullptr;
	}

	const IniDocument* IniLayers::FindScalarLayer(std::string_view section, std::string_view key, std::size_t count) const
	{
		for (std::size_t index = std::min(count, m_Layers.size()); index-- > 0;)
		{
			const auto& layer = m_Layers[index];
			if (layer.Has(section, key))
				return &layer;
			if (layer.HasListEdits(section, key))
			{
				// At the first + or - line in the file.
				for (const auto& line : layer.m_Lines)
					if ((line.Kind == IniDocument::LineKind::ListAdd || line.Kind == IniDocument::LineKind::ListRemove) &&
						line.Section == section && line.Key == key)
						layer.FailValue(line, "is edited with + or -, so it holds a list; read it as a list");
			}
		}
		return nullptr;
	}

	std::optional<std::vector<std::string>> IniLayers::ComposeList(std::string_view section, std::string_view key,
		std::size_t count) const
	{
		std::optional<std::vector<std::string>> list;
		for (std::size_t index = 0; index < std::min(count, m_Layers.size()); ++index)
		{
			const auto& layer = m_Layers[index];
			if (auto items = layer.FindList(section, key))
			{
				list = std::move(*items);
				continue;
			}
			for (auto& [edit, items] : layer.ListEdits(section, key))
			{
				if (!list)
					list.emplace();
				for (auto& item : items)
				{
					const bool present = std::find(list->begin(), list->end(), item) != list->end();
					if (edit == IniListEdit::Add && !present)
						list->push_back(std::move(item));
					else if (edit == IniListEdit::Remove)
						std::erase(*list, item);
				}
			}
		}
		return list;
	}

	std::optional<std::string> IniLayers::Find(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindScalarLayer(section, key, m_Layers.size());
		return layer ? layer->Find(section, key) : std::nullopt;
	}

	std::optional<std::vector<std::string>> IniLayers::FindList(std::string_view section, std::string_view key) const
	{
		return ComposeList(section, key, m_Layers.size());
	}

	std::optional<bool> IniLayers::FindBool(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindScalarLayer(section, key, m_Layers.size());
		return layer ? layer->FindBool(section, key) : std::nullopt;
	}

	std::optional<std::int64_t> IniLayers::FindInt(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindScalarLayer(section, key, m_Layers.size());
		return layer ? layer->FindInt(section, key) : std::nullopt;
	}

	std::optional<double> IniLayers::FindDouble(std::string_view section, std::string_view key) const
	{
		const auto* layer = FindScalarLayer(section, key, m_Layers.size());
		return layer ? layer->FindDouble(section, key) : std::nullopt;
	}

	template<typename Value, typename Read, typename Write>
	void IniLayers::SetUserValue(std::string_view section, std::string_view key, const Value& value, Read read, Write write)
	{
		auto& user = User();
		const auto* below = FindScalarLayer(section, key, m_Layers.size() - 1);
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
		auto& user = User();
		const std::vector<std::string> wanted(items.begin(), items.end());
		const auto below = ComposeList(section, key, m_Layers.size() - 1);
		if (below == wanted)
		{
			user.Remove(section, key);
			return;
		}
		if (below)
		{
			// Store the change as + and - lines, so items the defaults add later still reach the user.
			std::vector<std::string> removed;
			std::vector<std::string> added;
			for (const auto& item : *below)
				if (std::find(wanted.begin(), wanted.end(), item) == wanted.end() &&
					std::find(removed.begin(), removed.end(), item) == removed.end())
					removed.push_back(item);
			for (const auto& item : wanted)
				if (std::find(below->begin(), below->end(), item) == below->end())
					added.push_back(item);
			if (removed.empty())
				user.RemoveListEdit(section, key, IniListEdit::Remove);
			else
				user.SetListEdit(section, key, IniListEdit::Remove, removed);
			if (added.empty())
				user.RemoveListEdit(section, key, IniListEdit::Add);
			else
				user.SetListEdit(section, key, IniListEdit::Add, added);
			// Edits keep the inherited order and cannot repeat an item; anything else is stored whole.
			if (ComposeList(section, key, m_Layers.size()) == wanted)
				return;
		}
		user.SetList(section, key, items);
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
			auto key = Trim(trimmed.substr(0, equals));
			auto kind = IniDocument::LineKind::Key;
			if (key.starts_with('+') || key.starts_with('-'))
			{
				kind = key.starts_with('+') ? IniDocument::LineKind::ListAdd : IniDocument::LineKind::ListRemove;
				key = Trim(key.substr(1));
			}
			if (key.empty())
				FailAt(source, number, columnAt(trimmed), "a key needs a name before =");
			if (section.empty())
				FailAt(source, number, columnAt(trimmed), "key \"" + std::string(key) + "\" comes before any [Section]");
			if (document.FindLine(section, key, kind))
				FailAt(source, number, columnAt(trimmed), "\"" + std::string(trimmed.substr(0, equals)) +
					"\" appears twice in [" + section + "]");
			const bool set = kind == IniDocument::LineKind::Key;
			if (set ? document.HasListEdits(section, key) : document.Has(section, key))
				FailAt(source, number, columnAt(trimmed), "key \"" + std::string(key) + "\" is both set and edited with + or - in [" +
					section + "]; a file does one or the other");
			const auto raw = Trim(trimmed.substr(equals + 1));
			line.Kind = kind;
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
