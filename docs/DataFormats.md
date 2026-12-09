# Data file formats: research and decisions

Status: **research done 2026-12-09; DF-1 to DF-5 decided 2026-12-09; yyjson vendored and the JSON, CSV and INI classes built the same day (section 7).**

The owner asked on 2026-12-09, with the string-table decisions ED-D (JSON) and ED-E (ICU MessageFormat) in [EditorDesign.md](EditorDesign.md): the engine provides JSON reading and writing wrapped in a proper class, plus readers for other data formats, JSON and CSV first, chosen from research on what others use. This note holds that research, the engine's current state and the decisions. Web sources were read on 2026-12-09; items marked *unverified* were not confirmed on a page read that day.

## 1. What the engine has today

Every engine reader is hand-written. Third-party text parsers are used only inside importers: cgltf (glTF JSON, with its own internal jsmn tokenizer), ufbx (FBX) and stb_image (the Radiance `.hdr` header). No engine code reads or writes JSON or CSV outside those; Python scripts read the JSON build profiles and the frame-trace CSV.

| Format | Reader | Writer | Kind | Errors |
| --- | --- | --- | --- | --- |
| `raven-project 3` | `Scene/SceneProject.cpp` `Decode` | `ProjectText::FormatSettings`, `ProjectUpgrade`, `PlayerContent` | Line reader | Line only |
| `.ravenasset` sidecars and part tables | `Assets/ContentIndex.cpp` `ParseSidecar` | `FormatSidecar` | Line reader | Line only |
| `.ravensound` | `Audio/SoundEvent.cpp` `ParseSoundEvent` | Arena tool | Line reader; `#` cut even inside quotes | Line only |
| `.ravenmaterial` | `Renderer/MaterialFile.cpp` `ParseMaterial` | `GltfModel.cpp` | Line reader; `#` cut even inside quotes | Line only |
| Scene text (`dump`/`apply`) and user data text (settings, bindings) | `Scene/SceneFile.cpp` `FromText` (the only real tokenizer) | `ToText` | Tokenizer with escapes | The offending line's text, no number |
| `.ravenlaunch`, `WatchedInputs.txt`, DXC `.d` | Host, GameModule, ShaderLibrary | Scripts, CMake, DXC | Prefix and line splitters | None |
| Frame trace CSV | Python only | `Core/FrameTrace.cpp` (its own `Quote`; system names are written unquoted) | Writer only | n/a |

Shared helpers are few: `Core/TextFormat` `StripComment` (used by two of the four line readers), `Files::ReadText`/`WriteAtomic`, `PathText`. Number parsing, quoting and shortest-number writing exist only as file-local copies (`SceneFile.cpp`, `FrameTrace.cpp`). The code-quality item CQ2-DATA-10 already proposes one shared line reader for the four `raven-*` formats.

## 2. What others use

| Engine or game | Settings | Designer tables | Strings | Exchange with outside tools |
| --- | --- | --- | --- | --- |
| Unreal 5 | Layered `.ini` | DataTables imported from CSV or JSON | String tables in CSV; pipeline files in JSON | PO export and import |
| Unity 6 | PlayerPrefs (registry) | Its own YAML for assets | Localization package tables | CSV, XLIFF 1.2/2.0, Google Sheets |
| Godot 4 | ConfigFile (INI-like, "not standardized") | `.tres` text resources | CSV (plural columns since 4.6) or PO | PO, CSV from spreadsheets |
| O3DE | JSON settings registry with JSON Patch | – | – | – |
| Flax | JSON | JSON assets | JSON string tables | PO import |
| Defold | INI | Protobuf text | Community JSON, Lua or CSV | Sheets → JSON (community) |
| Bevy | – | RON scenes; a community plugin adds JSON, TOML, YAML, CSV, XML | – | – |
| Paradox (Clausewitz) | – | Own `key = { }` script | `.yml` that is not real YAML (UTF-8 with BOM) | Community validators |
| StarCraft II / Warcraft III | – | SC2 XML; WC3 SLK spreadsheets | `key=value` text per language | Excel |
| Factorio | `config.ini` | Lua prototypes | INI-like `.cfg` per language | – |
| RimWorld | – | XML Defs with XML patches | XML per language | – |
| Total War | – | Binary tables | Binary | Mod tool exports TSV for Excel |

Sources: Unreal configuration files, data-driven gameplay, DataTable Python API, string tables and localization tools (dev.epicgames.com); Unity text scene format, PlayerPrefs, Localization XLIFF and changelog (docs.unity.com, docs.unity3d.com); Godot ConfigFile, TSCN, localization with spreadsheets and gettext (docs.godotengine.org); O3DE settings (docs.o3de.org); Flax localization (docs.flaxengine.com); Defold project settings (defold.com); bevy_scene and bevy_common_assets (docs.rs); cwtools, Steam and Paradox forums; s2editor-guides; war3mpq SLK; Factorio mod structure and localisation (lua-api.factorio.com, wiki.factorio.com); RimWorld wiki; RPFM manual.

**The pattern.**
- Designers keep tables in Google Sheets or Excel. A CSV or JSON export is committed to version control and loaded by the game; Hutch, Bugnet and a GDC spreadsheet microtalk describe this. Unreal's DataTables and Godot's CSV translations follow the same model.
- Settings are mostly an engine's own INI dialect.
- Long-lived mod scenes prefer hand-edited text that diffs and patches well: XML, their own script, or Lua.

**Translation services** (from each service's format documentation):
- **Crowdin:** JSON, XLSX, ARB, XLIFF 1.2/2.0, PO and CSV. Its JSON and XLSX pages say plurals are not supported there, and its ICU support is *unverified*.
- **Lokalise:** flat, nested and structured JSON, ARB, CSV, XLSX, PO, YAML and XLIFF 1.2.
- **Phrase:** XLIFF 1.2/2.0 and i18next JSON. Its ICU support is *unverified*.
- **Smartling:** CSV, PO, ICU MessageFormat, JSON, XLIFF 1.2/2.0, XLSX and YAML.
- **Weblate:** PO, XLIFF, CSV, XLSX, ARB, i18next JSON, Format.JS JSON (which is ICU MessageFormat), TOML, INI and YAML.

Vendor guidance favours XLIFF for professional translation tools, and CSV or XLSX with context and comment columns for translators who work in spreadsheets (gridly.com, moddb.com localization-kit tutorial).

**Correction to the ED-E comparison.** It said translation services check ICU MessageFormat inside JSON. That is confirmed for Smartling and Weblate, but *unverified* for Crowdin and Phrase. The choice of ICU MessageFormat stands: it is the one plural syntax every one of these services can carry, whether as ICU in JSON or through an XLIFF or CSV export. Plural forms inside plain JSON depend on the service.

## 3. Formats

| Format | Standard | Strengths | Weaknesses | Typical game use |
| --- | --- | --- | --- | --- |
| JSON | RFC 8259 / ECMA-404, stable | Universal; every tool and translation service reads it | No comments, no trailing commas, no integer/float distinction | Tables, string tables, saves, settings |
| JSONC / JSON5 | JSONC: community draft; JSON5 1.0.0 (2018) | Comments and trailing commas for hand editing | Dialects differ; outside tools may reject them | Hand-edited config (VS Code) |
| CSV | RFC 4180 (informational, 2005); no single master spec | What spreadsheets and vendors exchange | Excel uses `;` in many locales, saves the system code page unless "CSV UTF-8" is chosen, and needs a BOM to open UTF-8 correctly | Designer tables, string tables |
| TSV | No formal spec | No quoting trouble for ordinary text | Tabs and newlines in text need escaping | Mod-tool table export |
| XML | W3C XML 1.0, stable | Schemas; XLIFF is XML; patching | Verbose | Mod data (RimWorld, SC2), XLIFF |
| YAML | 1.2.2 (2021) | Readable | Large spec; 1.1's `no`/`yes` booleans (the "Norway problem"); unsafe loaders; alias bombs | Unity and Stride assets |
| TOML | v1.1.0 (December 2025) | Typed, unambiguous, comments | Awkward for deep or row data | Settings |
| INI | None | Trivial; familiar to players | Every implementation is a dialect | Engine and player settings |
| XLIFF | 2.1 OASIS Standard (2018); 2.2 Committee Specification (2025) | Built for translation exchange; keeps tags intact | XML; only for translation | Exchange with translation vendors |
| CBOR / MessagePack / FlatBuffers | RFC 8949 / community spec / Google | Compact binary | Not readable | Runtime and network data |

Sources: rfc-editor.org (RFC 8259, RFC 8949), spec.json5.org, jsonc.org, datatracker.ietf.org (RFC 4180), iana.org text/csv, learn.microsoft.com (Excel CSV), yaml.org (1.2.2, bool type), toml.io v1.1.0, docs.oasis-open.org (XLIFF 2.2), blog.unicode.org (CLDR 47 and MessageFormat 2).

## 4. Libraries (C++, checked on GitHub releases 2026-12-09)

**JSON**

| Library | License | Latest | Read / write | Line, column | Comments, trailing commas | Numbers | Speed (published) | Notes |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **yyjson** | MIT | 0.13.0, 2026-09-08 | Immutable and mutable DOM; pretty output; keeps document order | `yyjson_locate_pos` | Flags; full JSON5 optional | Exact int64, uint64, double; round-trip output | Parse 1.7–2.4 GB/s, write 1.4–2.0 GB/s | One `.c` and one `.h`, C89; validates UTF-8; allocator hook; error codes. Used by DuckDB |
| nlohmann/json | MIT | 3.12.0, 2025-04-11 | DOM and SAX | Yes | Comments; trailing commas unreleased | Exact; round-trip | About 80 MB/s | Most widely used; slow parse and heavy compile |
| simdjson | Apache-2.0 / MIT | 5.4.1, 2026-12-05 | Mostly read; writer new and changing | No | No | Exact | Several GB/s | Input needs padding |
| glaze | MIT | 9.1.0, 2026-10-28 | Reflection into structs | Yes | Read only | Exact | About 1.2 GB/s | C++23 templates, slow compiles, fast-moving API |
| RapidJSON | MIT | 1.1.0, **2016** | DOM and SAX | Offset only | Flags | Exact | 0.3–0.8 GB/s | Two 2024 CVEs fixed only in unreleased code; used by O3DE |
| Boost.JSON, jsoncons | BSL-1.0 | Current | DOM and streaming | No / yes | Yes | Exact | Mid-range | Boost dependencies / heavy headers |

Unreal, Godot and Unity each have their own JSON code.

**CSV.** Unreal (`FCsvParser`) and Godot (`get_csv_line` / `store_csv_line`) write their own. RFC 4180 needs quoted fields, doubled quotes, line breaks inside quotes, CRLF or LF and a BOM skip: a few hundred lines, with exact line and column in errors. The best library, if wanted, is vincentlaucsb/csv-parser (MIT, 5.8.0, 2026-11-12). rapidcsv handles quoted line breaks only behind an option, and fast-cpp-csv-parser not at all.

**Others, for later.**
- **XML:** pugixml (MIT, 1.16, 2026-06-16; errors give a byte offset, which the wrapper turns into line and column).
- **TOML:** toml++ (MIT, 3.5.1, 2026-11-22; TOML 1.1).
- **YAML:** rapidyaml (MIT, 0.16.0, 2026-07-22; about 30× yaml-cpp).
- **INI:** inih (BSD-3, read only).

Sources: each project's GitHub repository and releases page (ibireme/yyjson, nlohmann/json, simdjson/simdjson, stephenberry/glaze, Tencent/rapidjson with its CVE issues and NVD CVE-2024-38517, boost.org, danielaparker/jsoncons, vincentlaucsb/csv-parser, d99kris/rapidcsv, ben-strasser/fast-cpp-csv-parser, zeux/pugixml, marzer/tomlplusplus, biojppm/rapidyaml, benhoyt/inih). The speed figures are the projects' own tables.

## 5. Shape of the engine classes (delegated technical design)

- **One value tree for tree formats.** It holds null, bool, signed and unsigned integers, double, string, array, and an object that keeps its key order. JSON reads and writes it; XML or TOML can read into it later.
- **CSV gets its own table class.** A table is rows of text cells with a header, not a tree. It converts cells to numbers on request, and reports errors with row and column.
- **Errors.** Every reader throws a data-file error naming the file, line and column.
- **Writing.** Output is deterministic: document key order, shortest exact numbers, LF line endings, UTF-8 (CSV follows its dialect, DF-4). A file then diffs cleanly in version control and reads back to the same values.
- **Library behind a seam.** A third-party parser stays behind the engine's class in `Private/` (the vendoring rule), so games see only Raven types. Public headers sit beside `Files.hpp` under `Raven/Core/`, since games and tools read designer tables too.
- **Existing formats stay as they are.** The `raven-*` line formats and the scene text are Raven's own and keep their readers. Their shared line reader stays the separate CQ2-DATA-10 item. The frame-trace CSV writer and the Python build profiles move to the new classes when next touched.

## 6. Decisions for the owner

Five decisions, brought one at a time:
- **DF-1** (scope): which formats are supported, and when. *Decided 2026-12-09.*
- **DF-2** (licence and download): the JSON library. *Decided 2026-12-09.*
- **DF-3** (designer-visible): what JSON files may contain beyond standard JSON. *Decided 2026-12-09.*
- **DF-4** (designer-visible): the CSV dialect and encoding. *Decided 2026-12-09.*
- **DF-5** (designer- and player-visible, added with DF-1): the INI dialect and which settings files use it. *Decided 2026-12-09.*

### DF-1 — Which formats, and when

| Option | Strength | Cost |
| --- | --- | --- |
| **(a) JSON and CSV now; XML (with XLIFF) when translation vendors or mods need it; TOML, YAML and INI not planned** | Covers what every engine and translation service shares (tables, string tables, spreadsheets); XML has two real triggers (vendor XLIFF, RimWorld-style mod data) | Hand-edited settings stay in Raven's scene text; vendors who insist on XLIFF wait for the trigger |
| (b) JSON, CSV and XML now | XLIFF and mod data ready early | A library and a reader nothing uses yet |
| (c) JSON, CSV, XML, TOML and YAML now | Every common format | Three readers without a user; YAML's safety and ambiguity problems |

**Recommendation: (a).**

**Decided 2026-12-09: (a) plus INI** (owner: "A approved + ini. I found ini is good for settings, from my past experience. Json become too long when writing setup files"). JSON and CSV for data, INI for settings files, XML when XLIFF or mod data needs it; TOML and YAML are not planned. INI has no standard, so Raven defines its dialect (DF-5).

**INI readers (research for DF-5).**
- **Settings in other engines:** Unreal layers `.ini` files (engine base, then project defaults, then the saved user file, each overriding the one before), and arrays take `+` and `-` prefixes. Godot's ConfigFile is INI-like with typed values. Defold, Skyrim and Factorio use plain `key = value` sections.
- **Libraries:** inih (BSD-3) reads only and reports the first error's line. mINI (MIT) writes and keeps formatting, but reports no error position.
- **Raven's reader (delegated):** an INI reader and writer of Raven's own, like CSV's. It gives line and column in errors, and when it rewrites a file it keeps the comments and key order, so a hand-edited file survives the engine saving one changed value.

### DF-3 — What JSON files may contain beyond standard JSON

| Option | What a designer sees | Strength | Cost |
| --- | --- | --- | --- |
| **(a) Comments and trailing commas when reading; Raven writes standard JSON** | `// note` and `/* note */` anywhere, and a comma after the last item, as in VS Code's own settings files ("JSON with Comments") | Hand-made tables can explain themselves; adding a row never breaks on a missing comma; editors already colour it | A file the engine re-saves loses its comments; files for translation services must stay standard (a check warns) |
| (b) Standard JSON only | Exactly RFC 8259 | Every tool, spreadsheet exporter and translation service reads every file | No way to leave a note in a table; a stray comma is an error |
| (c) JSON5 | (a) plus unquoted keys, single quotes, hex numbers, `Infinity` and `NaN` | Shortest to type by hand | Many tools and translation services reject it; two styles of the same table in one project |

**First recommendation: (a).** yyjson reads all three; the choice is which reader flags Raven turns on.

The owner asked why JSON needs comments at all. Reconsidered, the recommendation changed to (b): comments in JSON are mostly a developer-tool habit (VS Code's settings, `tsconfig.json`), and Raven's hand-edited files are INI since DF-1, which has comments. Tables and string tables are mostly written by tools, translation services expect standard JSON, and comments would vanish silently whenever the engine re-saved a file. Unreal's project and plugin files and Unity's package manifest are standard JSON too. Notes for translators and designers go in a field instead (Chrome's `messages.json` uses `"description"`, Flutter's ARB `"@key"` entries), which survives every tool.

**Decided 2026-12-09: (b) standard JSON only** (owner: "B approved"). Raven's JSON reader turns on no extension flags: a comment or a trailing comma is an error naming the file, line and column. Notes go in a field such as `"description"`, defined with the string-table layout.

### DF-4 — The CSV dialect and encoding

Excel on Korean Windows (the laptop's locale) shows the problem: its default "CSV" save writes the system code page (CP949), not UTF-8, and it opens a UTF-8 file without a byte-order mark (BOM) as CP949, so Hangul turns to garbage. Its "CSV UTF-8 (Comma delimited)" save writes UTF-8 with a BOM, CRLF line endings and RFC 4180 quoting. Google Sheets exports UTF-8 without a BOM.

| Option | What a designer sees | Strength | Cost |
| --- | --- | --- | --- |
| **(a) Excel's "CSV UTF-8" exactly** | Comma separators, RFC 4180 quoting, the first row names the columns, UTF-8. Raven reads files with or without a BOM and with CRLF or LF; a file that is not UTF-8 is an error saying to save as "CSV UTF-8". Raven writes a BOM, CRLF and quotes only where needed | A Raven-written file opens correctly in Excel by double-click, in every language; saving it back from Excel changes only the edited cells; Google Sheets exports read as they are | Designers must pick "CSV UTF-8" in Excel's Save As once; the error message says so |
| (b) UTF-8 without a BOM | The same, but Raven writes no BOM | Cleanest for scripts and command-line tools | A Raven-written file opened in Korean Excel shows garbled Hangul |
| (c) Also accept the system code page and `;` separators | Any Excel save works | No Save As step | The reader must guess the encoding, and a file can be valid in two; the same file reads differently on PCs with other locales; ICU's converter data adds size. A silent misread is worse than a clear error |

**Recommendation: (a).** Cells stay text until code asks for a number, so `007` or a long ID is never changed the way Excel's own display changes it.

**Decided 2026-12-09: (a) Excel's "CSV UTF-8" exactly** (owner: "Approved"). Comma separators, RFC 4180 quoting, a header row, UTF-8. Raven reads with or without a BOM and with CRLF or LF, and rejects a file that is not UTF-8 with a message naming Excel's "CSV UTF-8" save type. It writes a BOM, CRLF and quotes only where needed. Cells are text until read as numbers.


### DF-5 — The INI dialect, and which settings use it

| Option | What a designer or player sees | Strength | Cost |
| --- | --- | --- | --- |
| **(a) Layered settings** | `[Section]`, `key = value`, `;` or `#` comments, quotes only when a value needs them, lists as `a, b, c`. The engine's defaults, then the game's defaults file, then a user file that holds only the values the user changed | Short files; a game update changes defaults without overwriting a player's choices; a player's file shows only what they changed | Finding a value's origin means looking at up to three files (the editor can show it) |
| (b) One full file per scope | The same syntax; each file holds every setting | Each file is complete on its own | Long user files; a new default never reaches players who saved once |
| (c) Unreal-style arrays as well | (a) plus `+key`/`-key` to add to and remove from lists across layers | Lists can be extended by a game or mod without copying them | A rule designers must learn; few settings are lists |

Under each option these use INI: the editor's and the game's settings files (step F5), the player's graphics settings and key bindings (today `Graphics.ravendata.txt` and `Bindings.ravendata.txt` in Raven's scene text), and the player package's launch file. Saves, profiles and the project file stay in their current formats.

**Recommendation: (a).**

**Decided 2026-12-09: (a) layered settings** (owner: "I approve layered settings"), **then changed the same day to (c)** (owner: "I think layered plus Unreal style list editing would be better"). `[Section]`, `key = value`, `;` or `#` comments, quotes only when needed, lists as `a, b, c`. A value comes from the engine's defaults, then the game's defaults file, then the user file, which holds only what the user changed. A higher layer may edit an inherited list instead of replacing it: `+Key = a, b` adds the items the list lacks, `-Key = c` removes items, applied in file order. A key is either set or edited in one file, never both, and each `+` or `-` line appears once per section. A user's changed list is stored as `+`/`-` lines when they reproduce it, so items a game update adds to the defaults still reach that user; a reordered list is stored whole. The settings files listed above move to INI when step F5 builds them.

### DF-2 — The JSON library

| Option | Strength | Cost |
| --- | --- | --- |
| **(a) yyjson 0.13.0** (MIT, one `.c` and one `.h`) | About 2 GB/s read and write, so a 100 MB table parses in about 50–70 ms; exact 64-bit integers and doubles; line and column on errors; comments and trailing commas behind flags; checks UTF-8; active (0.13.0, 2026-09-08) | A download and one more vendored library; a C API the engine class wraps |
| (b) nlohmann/json 3.12.0 (MIT, one header) | The most widely used C++ JSON library; line and column on errors | About 80 MB/s, so a 100 MB table takes over a second; heavy compile times; no release in 2026 |
| (c) Raven's own parser | No download; full control; `from_chars`/`to_chars` already give exact numbers | A parser to write, fuzz and maintain; slower than (a) unless much work goes into speed |

**Recommendation: (a).** Under any option, games and tools see only Raven's classes, so the library can be swapped later.

**Decided 2026-12-09: (a)** (owner: "Approve a. Proceed with it"). yyjson 0.13.0 was downloaded the same day (three files, 756,745 bytes; hashes in `ThirdParty/yyjson/README.md`) and vendored unmodified, with its settings in `cmake/RavenYyjson.cmake` and `scripts/UpdateYyjson.cmake` to replace it. It builds as the static `RavenYyjson`, linked privately into RavenCore; its own file functions are compiled out, since Raven reads and writes files itself.

**No other library is needed for DF-1's formats (delegated, 2026-12-09).** CSV and INI get Raven's own readers and writers (section 4 and DF-1's INI research): CSV is a few hundred lines with exact error positions, and no INI library both writes files keeping comments and reports where a mistake is. ICU, already vendored, covers MessageFormat and plurals in string tables. XML, when its trigger comes, would bring pugixml, asked for as its own download then.

## 7. Implementation (2026-12-09)

Built on Windows after DF-5, as the delegated design in section 5. Games and tools include only Raven's headers; yyjson stays in `Private/Core/Json.cpp`.

| Piece | Public header | Implementation |
| --- | --- | --- |
| Errors | `Raven/Core/DataError.hpp`: `DataError` (moved from `Private/`) and `DataFileError` with file, line and column, printed as `file(line,column): message` so Visual Studio can jump to it | – |
| Value tree | `Raven/Core/DataValue.hpp`: `DataValue` (null, bool, Int, UInt above the int64 range, Double, string, array, `DataObject`) with `Try*` and throwing `As*` reads; `DataObject` keeps key order and indexes its keys past 16 entries | Header only |
| JSON | `Raven/Core/Json.hpp`: `Parse`, `ReadFile`, `Write`, `WriteFile` | `Private/Core/Json.cpp` on yyjson |
| CSV | `Raven/Core/CsvTable.hpp`: `CsvTable` (columns, text cells, `CellInt`/`CellDouble` with the cell's position), `Csv::Parse`/`ReadFile`/`Write`/`WriteFile` | `Private/Core/CsvTable.cpp` |
| INI | `Raven/Core/IniFile.hpp`: `IniDocument` (typed finds, edits that keep comments and order), `IniLayers` (DF-5 layering with `+`/`-` list edits; setting a value the lower layers give removes it from the user layer), `Ini::Parse`/`ReadFile`/`Write`/`WriteFile` | `Private/Core/IniFile.cpp` |
| Shared | – | `Private/Core/DataText.hpp/.cpp`: UTF-8 check, line and column, the 512 MB file limit and the 128-level nesting limit |

**Choices made while building (delegated).**
- **JSON numbers:** Int never reads from a Double, so `1.5` in a count is an error, not a silent 1; Double reads accept whole numbers. A whole number beyond 64 bits is an error naming its path, not a rounded double.
- **JSON errors:** syntax errors point at the offending character (a trailing comma at the comma itself); errors found after parsing (a duplicate key, nesting past 128 levels) name the JSON path, such as `/items/3/cost`. A leading byte-order mark is skipped, which RFC 8259 permits, so this is not one of DF-3's extensions.
- **JSON output:** four-space indents, a final newline, UTF-8 text unescaped.
- **CSV:** blank lines are skipped; a lone empty cell in a one-column table is therefore written as `""`. A row with the wrong number of cells, a duplicate or empty column name, and an unclosed or undoubled quote are errors at their position.
- **INI:** comments take whole lines, so values may hold `;` and `#`; keys outside a section, repeated sections and repeated keys are errors; `true`/`false` are the only booleans; values are one line, quoted only for edge spaces or a leading quote (`\"` and `\` inside); list items are quoted when they hold a comma. `+` and `-` add only missing items and remove every copy; removing an absent item is not an error, so a mod can remove what an older default had; reading a list-edited key as a single value is an error at its first edit line. Edits rewrite only the edited key's line; new keys go after their section's last key, new sections at the end.

**Measured** (Release, i7-12700H, generated tables with Korean text; three runs each, typical):
- JSON: a 60 MB file of 400,000 objects parses into the tree in about 205 ms and writes in about 135 ms.
- CSV: a 24 MB file of 400,000 rows and 5 columns parses in about 145 ms and writes in about 60 ms.
- Two fixes found by the measurement are in: the object index is allocated only past 16 keys (an empty standard map allocates on MSVC, which made JSON 2.6 times slower), and CSV columns are counted once per line instead of once per cell (1.6 times faster).
- Debug is about 20 times slower in Raven's own code (a 14 MB JSON file in 1.3 s, a 5 MB CSV in 1.05 s). Trigger: when a game's tables or string tables take more than a second to load in Debug, compile these four files optimized in Debug, as the text libraries are (`RAVEN_TEXT_OPTIMIZE_DEBUG`).

**Checked:** Debug and Release build without warnings; `Tests/DataFormatsTests.cpp` (CPU) guards the decided dialects, round trips and error positions for string tables and the F5 settings files, and failed once on a wrong expected position before passing; GCC 13 compiles the new files without warnings (`-Wall -Wextra`, WSL syntax check). Not yet used by engine code: string tables and the F5 settings files are the first users.
