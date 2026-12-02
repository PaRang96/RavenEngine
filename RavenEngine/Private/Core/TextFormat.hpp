#pragma once

#include <string>

namespace Raven
{
	// The raven-* text formats (project files, asset sidecars): a line's comment starts at the first # outside a
	// quoted string, so quoted names may contain # (FD-23's repeated part names, Name#2) and escaped quotes.
	// One reader for every format (docs/CodingRules.md, rule 4); file format, never change.
	void StripComment(std::string& line);
}
