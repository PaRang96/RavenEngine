#include "Core/TextFormat.hpp"

namespace Raven
{
	void StripComment(std::string& line)
	{
		bool quoted = false;
		bool escaped = false;
		for (std::size_t index = 0; index < line.size(); ++index)
		{
			const char value = line[index];
			if (!escaped && value == '"')
				quoted = !quoted;
			if (!quoted && value == '#')
			{
				line.resize(index);
				return;
			}
			escaped = quoted && !escaped && value == '\\';
		}
	}
}
