#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/UI/Ui.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven::Text
{
	// Normalizes a BCP 47 language tag ("ko-kr" or "ko_KR" to "ko-KR"); empty when it is not one.
	RAVEN_API std::string NormalizeLanguageTag(std::string_view tag);
	// The tag and its parents, most specific first: "zh-Hant-TW", "zh-Hant", "zh".
	std::vector<std::string> LanguageChain(std::string_view tag);

	// A game's string tables (docs/UIDesign.md, string tables; docs/EditorDesign.md, ED-D and ED-E): one JSON file per
	// language in a folder, Strings/<tag>.json, each a flat object from keys to ICU MessageFormat messages. A message
	// is formatted in the language of the table it came from, so its plural rules and number style match its words.
	// Lookup walks the current language's chain, then the source language, then shows the key as a source-language
	// message. A bad table or message gives one log line and falls back (FD-06).
	//
	// ICU's data must be loaded first (TextSystem). Main thread only; Format caches compiled messages.
	class StringTables
	{
	public:
		// folder may be empty or missing: then every key is its own message. watch reloads the tables in use when their
		// files change (development).
		RAVEN_API StringTables(std::filesystem::path folder, std::string_view sourceLanguage, bool watch);
		RAVEN_API ~StringTables();
		StringTables(const StringTables&) = delete;
		StringTables& operator=(const StringTables&) = delete;

		RAVEN_API const std::string& GetLanguage() const noexcept;
		RAVEN_API const std::string& GetSourceLanguage() const noexcept;
		// The source language and every language with a table, sorted.
		RAVEN_API std::vector<std::string> GetLanguages() const;
		// Throws std::invalid_argument for a malformed tag. Any well-formed tag is kept; text comes from the tables
		// along its chain.
		RAVEN_API void SetLanguage(std::string_view language);
		// The first of `preferred` (most preferred first) whose chain reaches a table, else the source language.
		RAVEN_API std::string PickLanguage(std::span<const std::string> preferred) const;
		// Takes tables reloaded since the last call; returns true when any changed.
		RAVEN_API bool Update();
		RAVEN_API std::string Format(const UI::UiText& text) const;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
