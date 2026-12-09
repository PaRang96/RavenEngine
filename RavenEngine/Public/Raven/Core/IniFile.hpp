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
#include <utility>
#include <vector>

namespace Raven
{
	// A layer's change to a list it inherits (DF-5 (c)): `+Key = a, b` adds items the list lacks,
	// `-Key = c` removes items.
	enum class IniListEdit : std::uint8_t
	{
		Add,
		Remove,
	};

	// A settings file in Raven's INI dialect (docs/DataFormats.md, DF-5):
	//
	//   ; A comment line (or #). Comments take whole lines, so a value may hold ; and #.
	//   [Graphics]
	//   Quality = High
	//   ; Quotes only when a value needs them, with \" and \\ inside.
	//   Title = "  kept spaces  "
	//   ; Lists separate items with commas.
	//   Languages = en, ko, "a, b"
	//   ; In a higher layer (IniLayers), edit an inherited list instead of replacing it.
	//   +Languages = ja
	//   -Languages = ko
	//
	// Every key belongs to a section; a section, a key, or a key's + or - line appears once within its
	// section, and a key is either set or edited with + and -, never both in one file. Booleans are true or
	// false, numbers use the C locale. Values are one line. Mistakes throw DataFileError at the line
	// and column. Editing keeps every other line, comment and the key order, so a hand-edited file
	// survives the engine saving one changed value.
	class IniDocument
	{
	public:
		IniDocument() = default;
		// The file or other name used in errors.
		explicit IniDocument(std::string source) : m_Source(std::move(source)) {}

		const std::string& Source() const noexcept { return m_Source; }
		// Whether the key is set (not only edited with + or -).
		RAVEN_API bool Has(std::string_view section, std::string_view key) const noexcept;
		RAVEN_API bool HasListEdits(std::string_view section, std::string_view key) const noexcept;
		RAVEN_API std::vector<std::string> Sections() const;
		RAVEN_API std::vector<std::string> Keys(std::string_view section) const;

		// Nothing when the key is absent.
		RAVEN_API std::optional<std::string> Find(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<std::vector<std::string>> FindList(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<bool> FindBool(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<std::int64_t> FindInt(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<double> FindDouble(std::string_view section, std::string_view key) const;
		// The key's + and - lines in file order, the order IniLayers applies them.
		RAVEN_API std::vector<std::pair<IniListEdit, std::vector<std::string>>> ListEdits(std::string_view section,
			std::string_view key) const;

		// Replaces the key's line in place, or adds the key at the end of its section, adding the
		// section at the end of the file when needed.
		RAVEN_API void Set(std::string_view section, std::string_view key, std::string_view value);
		RAVEN_API void SetList(std::string_view section, std::string_view key, std::span<const std::string> items);
		RAVEN_API void SetBool(std::string_view section, std::string_view key, bool value);
		RAVEN_API void SetInt(std::string_view section, std::string_view key, std::int64_t value);
		RAVEN_API void SetDouble(std::string_view section, std::string_view key, double value);
		// Writes the key's + or - line. Setting a key removes its + and - lines, and the reverse.
		RAVEN_API void SetListEdit(std::string_view section, std::string_view key, IniListEdit edit,
			std::span<const std::string> items);
		RAVEN_API bool RemoveListEdit(std::string_view section, std::string_view key, IniListEdit edit);
		// Removes the key's line and its + and - lines. False when there were none.
		RAVEN_API bool Remove(std::string_view section, std::string_view key);

	private:
		friend struct IniDocumentAccess;
		friend class IniLayers;

		enum class LineKind : std::uint8_t
		{
			Other,
			Section,
			Key,
			ListAdd,
			ListRemove,
		};

		struct Line
		{
			// As written, without the line break.
			std::string Text;
			LineKind Kind = LineKind::Other;
			// The section's name, or for a key the section it belongs to.
			std::string Section;
			// Without a + or - prefix.
			std::string Key;
			// The value as written, trimmed, with its quotes.
			std::string Raw;
			// 1-based; 0 for a line added in code.
			std::uint32_t Number = 0;
			std::uint32_t ValueColumn = 0;
		};

		const Line* FindLine(std::string_view section, std::string_view key, LineKind kind = LineKind::Key) const noexcept;
		std::vector<std::string> DecodeList(const Line& line) const;
		void SetRaw(std::string_view section, std::string_view key, LineKind kind, std::string raw);
		bool RemoveLines(std::string_view section, std::string_view key, LineKind kind);
		[[noreturn]] void FailValue(const Line& line, std::string_view message) const;

		std::string m_Source;
		std::vector<Line> m_Lines;
	};

	// Layered settings (DF-5 (c)): documents from lowest to highest (the engine's defaults, the game's
	// defaults, the user's file); a value comes from the highest layer that has the key. A list is built
	// upward: a layer that sets it replaces it, and a layer's + and - lines add the items it lacks and
	// remove items, in file order. The last layer is the user's, and it holds only what the user
	// changed: setting a value the layers below already give removes it from the user layer, and a
	// changed list is stored as + and - lines when they reproduce it, so later default items still
	// reach the user.
	class IniLayers
	{
	public:
		RAVEN_API void Push(IniDocument document);
		std::size_t LayerCount() const noexcept { return m_Layers.size(); }
		const IniDocument& Layer(std::size_t index) const { return m_Layers.at(index); }
		// The last layer. Throws std::logic_error when there is none.
		RAVEN_API IniDocument& User();

		// The highest layer that sets the key or edits it with + and -, or nothing.
		RAVEN_API const IniDocument* FindLayer(std::string_view section, std::string_view key) const noexcept;
		RAVEN_API std::optional<std::string> Find(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<std::vector<std::string>> FindList(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<bool> FindBool(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<std::int64_t> FindInt(std::string_view section, std::string_view key) const;
		RAVEN_API std::optional<double> FindDouble(std::string_view section, std::string_view key) const;

		RAVEN_API void SetUser(std::string_view section, std::string_view key, std::string_view value);
		RAVEN_API void SetUserList(std::string_view section, std::string_view key, std::span<const std::string> items);
		RAVEN_API void SetUserBool(std::string_view section, std::string_view key, bool value);
		RAVEN_API void SetUserInt(std::string_view section, std::string_view key, std::int64_t value);
		RAVEN_API void SetUserDouble(std::string_view section, std::string_view key, double value);

	private:
		// Among the first `count` layers: the highest that sets the key, or nothing. Throws DataFileError
		// when a higher one edits it with + and -, since the key then holds a list.
		const IniDocument* FindScalarLayer(std::string_view section, std::string_view key, std::size_t count) const;
		// The list the first `count` layers build.
		std::optional<std::vector<std::string>> ComposeList(std::string_view section, std::string_view key,
			std::size_t count) const;
		template<typename Value, typename Read, typename Write>
		void SetUserValue(std::string_view section, std::string_view key, const Value& value, Read read, Write write);

		std::vector<IniDocument> m_Layers;
	};

	namespace Ini
	{
		RAVEN_API IniDocument Parse(std::string_view text, std::string_view source);
		RAVEN_API IniDocument ReadFile(const std::filesystem::path& path);
		// Every line as kept or edited, LF line endings, a final newline, UTF-8 without a byte-order mark.
		// File format; never change without a reader that still accepts older files.
		RAVEN_API std::string Write(const IniDocument& document);
		RAVEN_API void WriteFile(const std::filesystem::path& path, const IniDocument& document);
	}
}
