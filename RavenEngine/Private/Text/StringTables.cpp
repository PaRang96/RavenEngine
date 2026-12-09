// String tables (docs/UIDesign.md; docs/EditorDesign.md, ED-D and ED-E): per-language JSON files of ICU MessageFormat
// messages, formatted with ICU's i18n library in each table's own language.
#include "Text/StringTables.hpp"

#include "Assets/SettledFileWatch.hpp"
#include "Core/ImporterVersions.hpp"
#include "Raven/Core/DataError.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Json.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"

#include <unicode/fmtable.h>
#include <unicode/fieldpos.h>
#include <unicode/locid.h>
#include <unicode/msgfmt.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Raven::Text
{
	namespace
	{
		// A table is text a translator edits; far below this.
		constexpr std::size_t MaxTableBytes = 64 * 1024 * 1024;

		struct StringHash
		{
			using is_transparent = void;
			std::size_t operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
		};
		using MessageMap = std::unordered_map<std::string, std::string, StringHash, std::equal_to<>>;

		struct TableData
		{
			MessageMap Messages;
		};

		std::vector<std::byte> ReadTable(const std::filesystem::path& path)
		{
			return Files::ReadBinary(path, MaxTableBytes);
		}

		TableData DecodeTable(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			const auto source = PathToUtf8(path);
			const auto document = Json::Parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()),
				source);
			const auto* entries = document.TryObject();
			if (!entries)
				throw DataError(source + ": a string table is one JSON object from keys to messages");
			TableData table;
			table.Messages.reserve(entries->Size());
			for (const auto& [key, value] : *entries)
			{
				const auto* message = value.TryString();
				if (!message)
					throw DataError(std::format("{}: the value of \"{}\" is not text; a string table holds one message "
						"per key", source, key));
				table.Messages.emplace(key, *message);
			}
			return table;
		}

		bool IsAlphaNumeric(char character) noexcept
		{
			return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
				(character >= '0' && character <= '9');
		}

		bool IsLetters(std::string_view text) noexcept
		{
			return std::all_of(text.begin(), text.end(), [](char character)
			{
				return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
			});
		}

		char Lower(char character) noexcept { return character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character; }
		char Upper(char character) noexcept { return character >= 'a' && character <= 'z' ? character - 'a' + 'A' : character; }

		std::string ErrorText(UErrorCode status) { return u_errorName(status); }
	}

	std::string NormalizeLanguageTag(std::string_view tag)
	{
		// language[-script][-region][-variant...]: two or three letters, then four letters, then two letters or three
		// digits, then subtags of one to eight letters or digits (BCP 47's common forms).
		std::string result;
		std::size_t index = 0;
		for (std::size_t start = 0; start <= tag.size(); ++index)
		{
			const auto end = std::min(tag.find_first_of("-_", start), tag.size());
			const auto part = tag.substr(start, end - start);
			if (part.empty() || part.size() > 8 || !std::all_of(part.begin(), part.end(), IsAlphaNumeric))
				return {};
			std::string subtag(part);
			if (index == 0)
			{
				if (subtag.size() < 2 || subtag.size() > 3 || !IsLetters(subtag))
					return {};
				std::transform(subtag.begin(), subtag.end(), subtag.begin(), Lower);
			}
			else if (subtag.size() == 4 && IsLetters(subtag))
			{
				std::transform(subtag.begin(), subtag.end(), subtag.begin(), Lower);
				subtag[0] = Upper(subtag[0]);
			}
			else if (subtag.size() == 2 && IsLetters(subtag))
				std::transform(subtag.begin(), subtag.end(), subtag.begin(), Upper);
			else
				std::transform(subtag.begin(), subtag.end(), subtag.begin(), Lower);
			if (!result.empty())
				result += '-';
			result += subtag;
			start = end + 1;
		}
		return result;
	}

	std::vector<std::string> LanguageChain(std::string_view tag)
	{
		std::vector<std::string> chain;
		std::string current = NormalizeLanguageTag(tag);
		while (!current.empty())
		{
			chain.push_back(current);
			const auto last = current.rfind('-');
			current = last == std::string::npos ? std::string{} : current.substr(0, last);
		}
		return chain;
	}

	struct StringTables::Impl
	{
		struct Table
		{
			std::string Tag;
			std::filesystem::path Path;
			icu::Locale Locale;
			TableData Data;
			std::unique_ptr<SettledFileWatch<TableData>> Watch;
		};

		// A key's message for the current language, compiled once: the table it came from, or none for the key itself.
		struct Compiled
		{
			std::unique_ptr<icu::MessageFormat> Format;
			const Table* From = nullptr;
		};

		std::filesystem::path Folder;
		std::string Source;
		icu::Locale SourceLocale;
		bool Watch = false;
		std::string Language;
		// Every table file found at start, by tag; a table loads the first time a language's chain reaches it.
		std::map<std::string, std::filesystem::path, std::less<>> Files;
		std::map<std::string, std::unique_ptr<Table>, std::less<>> Loaded;
		std::vector<Table*> Chain;
		mutable std::unordered_map<std::string, Compiled, StringHash, std::equal_to<>> Cache;
		mutable std::unordered_set<std::string, StringHash, std::equal_to<>> Reported;

		static icu::Locale MakeLocale(const std::string& tag)
		{
			UErrorCode status = U_ZERO_ERROR;
			auto locale = icu::Locale::forLanguageTag(tag, status);
			return U_SUCCESS(status) ? locale : icu::Locale::getRoot();
		}

		Table& Load(const std::string& tag, const std::filesystem::path& path)
		{
			auto table = std::make_unique<Table>(Table{ tag, path, MakeLocale(tag), {}, {} });
			std::optional<std::vector<std::byte>> bytes;
			try
			{
				bytes = ReadTable(path);
				table->Data = DecodeTable(*bytes, path);
				Log(LogLevel::Info, std::format("String table {}: {} messages", PathToUtf8(path), table->Data.Messages.size()));
			}
			catch (const std::exception& error)
			{
				// FD-06: one line, and the keys fall back past this table until it is fixed.
				Log(LogLevel::Error, std::string("String table not loaded: ") + error.what());
			}
			if (Watch)
				table->Watch = std::make_unique<SettledFileWatch<TableData>>(path, "string table",
					ImporterVersion::StringTable, ReadTable, DecodeTable, std::move(bytes));
			auto& result = *table;
			Loaded.emplace(tag, std::move(table));
			return result;
		}

		void BuildChain()
		{
			Chain.clear();
			Cache.clear();
			auto tags = LanguageChain(Language);
			for (auto& tag : LanguageChain(Source))
				if (std::find(tags.begin(), tags.end(), tag) == tags.end())
					tags.push_back(std::move(tag));
			for (const auto& tag : tags)
			{
				const auto file = Files.find(tag);
				if (file == Files.end())
					continue;
				const auto loaded = Loaded.find(tag);
				Chain.push_back(loaded != Loaded.end() ? loaded->second.get() : &Load(tag, file->second));
			}
		}

		void ReportOnce(std::string_view key, const std::string& message) const
		{
			if (Reported.emplace(key).second)
				Log(LogLevel::Warning, message);
		}

		const Compiled& Compile(std::string_view key) const
		{
			if (const auto found = Cache.find(key); found != Cache.end())
				return found->second;
			Compiled compiled;
			for (const auto* table : Chain)
			{
				const auto message = table->Data.Messages.find(key);
				if (message == table->Data.Messages.end())
					continue;
				UErrorCode status = U_ZERO_ERROR;
				auto format = std::make_unique<icu::MessageFormat>(icu::UnicodeString::fromUTF8(message->second),
					table->Locale, status);
				if (U_SUCCESS(status))
				{
					compiled = { std::move(format), table };
					break;
				}
				ReportOnce(key, std::format("{}: the message of \"{}\" is not ICU MessageFormat ({}); a fallback is shown",
					PathToUtf8(table->Path), key, ErrorText(status)));
			}
			if (!compiled.Format)
			{
				// The key as a message in the source language, so English keys with arguments need no table.
				UErrorCode status = U_ZERO_ERROR;
				auto format = std::make_unique<icu::MessageFormat>(icu::UnicodeString::fromUTF8(key), SourceLocale, status);
				if (U_SUCCESS(status))
					compiled.Format = std::move(format);
				else
					ReportOnce(key, std::format("The text key \"{}\" is not ICU MessageFormat ({}) and no table translates "
						"it; it is shown as it is", key, ErrorText(status)));
			}
			return Cache.emplace(std::string(key), std::move(compiled)).first->second;
		}
	};

	StringTables::StringTables(std::filesystem::path folder, std::string_view sourceLanguage, bool watch)
		: m_Impl(std::make_unique<Impl>())
	{
		auto& impl = *m_Impl;
		impl.Folder = std::move(folder);
		impl.Source = NormalizeLanguageTag(sourceLanguage);
		if (impl.Source.empty())
			throw std::invalid_argument("The source language \"" + std::string(sourceLanguage) + "\" is not a BCP 47 tag");
		impl.SourceLocale = Impl::MakeLocale(impl.Source);
		impl.Watch = watch;
		impl.Language = impl.Source;
		std::error_code error;
		if (!impl.Folder.empty() && std::filesystem::is_directory(impl.Folder, error))
			for (const auto& entry : std::filesystem::directory_iterator(impl.Folder, error))
			{
				const auto& path = entry.path();
				if (!entry.is_regular_file(error) || path.extension() != ".json")
					continue;
				const auto stem = PathToUtf8(path.stem());
				const auto tag = NormalizeLanguageTag(stem);
				if (tag.empty() || tag != stem)
					Log(LogLevel::Warning, std::format("String table {} is skipped: name tables by their BCP 47 tag, such "
						"as ko.json or pt-BR.json", PathToUtf8(path)));
				else
					impl.Files.emplace(tag, path);
			}
		impl.BuildChain();
	}

	StringTables::~StringTables() = default;

	const std::string& StringTables::GetLanguage() const noexcept { return m_Impl->Language; }
	const std::string& StringTables::GetSourceLanguage() const noexcept { return m_Impl->Source; }

	std::vector<std::string> StringTables::GetLanguages() const
	{
		std::vector<std::string> languages{ m_Impl->Source };
		for (const auto& [tag, path] : m_Impl->Files)
			if (tag != m_Impl->Source)
				languages.push_back(tag);
		std::sort(languages.begin(), languages.end());
		return languages;
	}

	void StringTables::SetLanguage(std::string_view language)
	{
		auto tag = NormalizeLanguageTag(language);
		if (tag.empty())
			throw std::invalid_argument("\"" + std::string(language) + "\" is not a BCP 47 language tag");
		if (tag == m_Impl->Language)
			return;
		m_Impl->Language = std::move(tag);
		m_Impl->BuildChain();
	}

	std::string StringTables::PickLanguage(std::span<const std::string> preferred) const
	{
		for (const auto& language : preferred)
			for (const auto& tag : LanguageChain(language))
				if (tag == m_Impl->Source || m_Impl->Files.contains(tag))
					return tag;
		return m_Impl->Source;
	}

	bool StringTables::Update()
	{
		bool changed = false;
		for (auto& [tag, table] : m_Impl->Loaded)
			if (table->Watch)
				if (auto data = table->Watch->Take())
				{
					table->Data = std::move(*data);
					changed = true;
					Log(LogLevel::Info, std::format("String table {} reloaded: {} messages", PathToUtf8(table->Path),
						table->Data.Messages.size()));
				}
		if (changed)
		{
			m_Impl->Cache.clear();
			m_Impl->Reported.clear();
		}
		return changed;
	}

	std::string StringTables::Format(const UI::UiText& text) const
	{
		const auto& compiled = m_Impl->Compile(text.Key);
		if (!compiled.Format)
			return std::string(text.Key);
		std::vector<icu::Formattable> arguments;
		arguments.reserve(text.Args.size());
		for (const auto& argument : text.Args)
			switch (argument.GetKind())
			{
			case UI::UiArg::Kind::Text:
				arguments.emplace_back(icu::UnicodeString::fromUTF8(argument.GetText()));
				break;
			case UI::UiArg::Kind::Integer:
				arguments.emplace_back(static_cast<int64_t>(argument.GetInteger()));
				break;
			case UI::UiArg::Kind::Number:
				arguments.emplace_back(argument.GetNumber());
				break;
			}
		icu::UnicodeString shown;
		icu::FieldPosition position;
		UErrorCode status = U_ZERO_ERROR;
		compiled.Format->format(arguments.data(), static_cast<int32_t>(arguments.size()), shown, position, status);
		if (U_FAILURE(status))
		{
			m_Impl->ReportOnce(text.Key, std::format("The message of \"{}\" could not be formatted ({}); its key is shown. "
				"Messages take numbered arguments: {{0}}, {{1}}", text.Key, ErrorText(status)));
			return std::string(text.Key);
		}
		std::string result;
		shown.toUTF8String(result);
		return result;
	}
}
