// Guards the data-format readers and writers (docs/DataFormats.md) that string tables (M9 F4) and the
// layered settings files (F5) are about to build on: the decided dialects, round trips and error
// positions.
#include "Support/Check.hpp"

#include "Raven/Core/CsvTable.hpp"
#include "Raven/Core/IniFile.hpp"
#include "Raven/Core/Json.hpp"

#include <limits>
#include <string>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	template<typename Body>
	DataFileError CaptureError(Body&& body)
	{
		try
		{
			body();
		}
		catch (const DataFileError& error)
		{
			return error;
		}
		Check(false, "a DataFileError was thrown", __FILE__, __LINE__);
		return DataFileError("", 0, 0, "");
	}

	void JsonRoundTrip()
	{
		const std::string text =
			"{\n"
			"    \"name\": \"드론\",\n"
			"    \"count\": 3,\n"
			"    \"huge\": 18446744073709551615,\n"
			"    \"scale\": 0.1,\n"
			"    \"tags\": [\n"
			"        true,\n"
			"        null\n"
			"    ],\n"
			"    \"empty\": {}\n"
			"}\n";
		const auto value = Json::Parse(text, "a.json");
		RAVEN_CHECK(value.Find("name")->AsString() == "드론");
		RAVEN_CHECK(value.Find("count")->AsInt() == 3);
		RAVEN_CHECK(value.Find("count")->AsDouble() == 3.0);
		RAVEN_CHECK(value.Find("huge")->Kind() == DataKind::UInt);
		RAVEN_CHECK(value.Find("scale")->AsDouble() == 0.1);
		RAVEN_CHECK(!value.Find("scale")->TryInt());
		RAVEN_CHECK_THROWS(value.Find("name")->AsInt());
		// Key order and number text survive, so a written file diffs only where values changed.
		RAVEN_CHECK(Json::Write(value) == text);

		DataObject object;
		for (int index = 0; index < 40; ++index)
			object.Set("k" + std::to_string(index), index);
		object.Remove("k3");
		RAVEN_CHECK(object.Find("k39")->AsInt() == 39 && !object.Find("k3") && object.Size() == 39);
		RAVEN_CHECK(Json::Parse(Json::Write(DataValue(object)), "b.json") == DataValue(object));
	}

	void JsonRejects()
	{
		// DF-3: standard JSON only.
		const auto comma = CaptureError([] { Json::Parse("{\n  \"a\": 1,\n}", "c.json"); });
		// At the offending comma itself.
		RAVEN_CHECK(comma.Line() == 2 && comma.Column() == 9 && comma.File() == "c.json");
		RAVEN_CHECK_THROWS(Json::Parse("// note\n{}", "c.json"));
		const auto duplicate = CaptureError([] { Json::Parse("{\"a\": {\"b\": 1, \"b\": 2}}", "d.json"); });
		RAVEN_CHECK(std::string(duplicate.what()).find("/a/b") != std::string::npos);
		RAVEN_CHECK_THROWS(Json::Parse("[\"\xC3\x28\"]", "e.json"));
		RAVEN_CHECK_THROWS(Json::Write(DataValue(std::numeric_limits<double>::infinity())));
		RAVEN_CHECK(Json::Parse("\xEF\xBB\xBF[1]", "f.json").AsArray().size() == 1);
	}

	void CsvDialect()
	{
		// DF-4: Excel's "CSV UTF-8": BOM, CRLF, quotes only where needed, line breaks inside quotes.
		const std::string text = "\xEF\xBB\xBFId,Name,Note\r\n007,드론,\"a, \"\"b\"\"\"\r\n8,\"two\nlines\",\r\n";
		const auto table = Csv::Parse(text, "t.csv");
		RAVEN_CHECK(table.RowCount() == 2 && table.Columns().size() == 3);
		RAVEN_CHECK(table.Cell(0, 0) == "007" && table.CellInt(0, 0) == 7);
		RAVEN_CHECK(table.Cell(0, 2) == "a, \"b\"" && table.Cell(1, 1) == "two\nlines");
		RAVEN_CHECK(Csv::Write(table) == "\xEF\xBB\xBFId,Name,Note\r\n007,드론,\"a, \"\"b\"\"\"\r\n8,\"two\nlines\",\r\n");
		const auto badNumber = CaptureError([&] { table.CellInt(1, table.Column("Name")); });
		RAVEN_CHECK(badNumber.Line() == 3 && badNumber.Column() == 3);
		RAVEN_CHECK(Csv::Parse("A,B\n1,2\n\n3,4", "u.csv").RowCount() == 2);

		const auto width = CaptureError([] { Csv::Parse("A,B\n1,2,3\n", "v.csv"); });
		RAVEN_CHECK(width.Line() == 2);
		const auto codePage = CaptureError([] { Csv::Parse("A\n\xB5\xE5\n", "w.csv"); });
		RAVEN_CHECK(codePage.Line() == 2 && std::string(codePage.what()).find("CSV UTF-8") != std::string::npos);
		RAVEN_CHECK_THROWS(Csv::Parse("A,A\n", "x.csv"));
		RAVEN_CHECK_THROWS(Csv::Parse("A\n\"open\n", "y.csv"));

		CsvTable single({ "Only" });
		single.AddRow({ "" });
		RAVEN_CHECK(Csv::Parse(Csv::Write(single), "z.csv").RowCount() == 1);
	}

	void IniLayering()
	{
		// DF-5: layered settings; editing keeps comments and order.
		const std::string defaults =
			"; Engine defaults\n"
			"[Graphics]\n"
			"Quality = High\n"
			"Scale = 1.5\n"
			"VSync = true\n"
			"Languages = en, ko, \"a, b\"\n";
		const std::string user =
			"# Only what the player changed\r\n"
			"[Graphics]\r\n"
			"Quality = Low\r\n";
		IniLayers layers;
		layers.Push(Ini::Parse(defaults, "Defaults.ini"));
		layers.Push(Ini::Parse(user, "User.ini"));
		RAVEN_CHECK(layers.Find("Graphics", "Quality") == "Low");
		RAVEN_CHECK(layers.FindDouble("Graphics", "Scale") == 1.5);
		RAVEN_CHECK(layers.FindBool("Graphics", "VSync") == true);
		RAVEN_CHECK((layers.FindList("Graphics", "Languages") == std::vector<std::string>{ "en", "ko", "a, b" }));
		RAVEN_CHECK(!layers.Find("Audio", "Volume"));

		// Back to the default leaves the user file holding nothing for it.
		layers.SetUser("Graphics", "Quality", "High");
		layers.SetUserDouble("Graphics", "Scale", 2.0);
		layers.SetUser("Audio", "Name", "  spaced  ");
		RAVEN_CHECK(Ini::Write(layers.User()) ==
			"# Only what the player changed\n"
			"[Graphics]\n"
			"Scale = 2\n"
			"\n"
			"[Audio]\n"
			"Name = \"  spaced  \"\n");
		RAVEN_CHECK(Ini::Parse(Ini::Write(layers.User()), "User.ini").Find("Audio", "Name") == "  spaced  ");

		const auto badBool = CaptureError([] { Ini::Parse("[A]\nOn = yes\n", "b.ini").FindBool("A", "On"); });
		RAVEN_CHECK(badBool.Line() == 2 && badBool.Column() == 6);
		RAVEN_CHECK(CaptureError([] { Ini::Parse("[A]\nX = 1\nX = 2\n", "c.ini"); }).Line() == 3);
		RAVEN_CHECK(CaptureError([] { Ini::Parse("X = 1\n", "d.ini"); }).Line() == 1);
		RAVEN_CHECK_THROWS(Ini::Parse("[A]\nX = \"open\n", "e.ini").Find("A", "X"));
	}

	void IniListEdits()
	{
		// DF-5 (c): +Key adds missing items to an inherited list, -Key removes items, in file order.
		using Items = std::vector<std::string>;
		IniLayers layers;
		layers.Push(Ini::Parse("[Game]\nLanguages = en, ko, \"a, b\"\nTitle = Raven\n", "Engine.ini"));
		layers.Push(Ini::Parse("[Game]\n-Languages = ko\n+Languages = ja, en\n", "Game.ini"));
		layers.Push(Ini::Parse("", "User.ini"));
		RAVEN_CHECK((layers.FindList("Game", "Languages") == Items{ "en", "a, b", "ja" }));
		const auto scalar = CaptureError([&] { layers.Find("Game", "Languages"); });
		RAVEN_CHECK(scalar.File() == "Game.ini" && scalar.Line() == 2);

		// A user change that edits can express is stored as edits, so later default items still arrive.
		layers.SetUserList("Game", "Languages", Items{ "en", "ja", "fr" });
		RAVEN_CHECK(Ini::Write(layers.User()) == "[Game]\n-Languages = \"a, b\"\n+Languages = fr\n");
		RAVEN_CHECK((layers.FindList("Game", "Languages") == Items{ "en", "ja", "fr" }));
		// A new order cannot be an edit, so the list is stored whole and replaces the edits.
		layers.SetUserList("Game", "Languages", Items{ "ja", "en" });
		RAVEN_CHECK(Ini::Write(layers.User()) == "[Game]\nLanguages = ja, en\n");
		layers.SetUserList("Game", "Languages", Items{ "en", "a, b", "ja" });
		RAVEN_CHECK(Ini::Write(layers.User()) == "[Game]\n");

		RAVEN_CHECK(CaptureError([] { Ini::Parse("[A]\nX = 1\n+X = 2\n", "f.ini"); }).Line() == 3);
		RAVEN_CHECK(CaptureError([] { Ini::Parse("[A]\n-X = 1\n-X = 2\n", "g.ini"); }).Line() == 3);
		RAVEN_CHECK(CaptureError([] { Ini::Parse("[A]\n+ = 1\n", "h.ini"); }).Line() == 2);
	}
}

int main()
{
	return RavenTests::Run("DataFormatsTests", []
	{
		RavenTests::JsonRoundTrip();
		RavenTests::JsonRejects();
		RavenTests::CsvDialect();
		RavenTests::IniLayering();
		RavenTests::IniListEdits();
	});
}
