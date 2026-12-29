#include "GltfWriter.hpp"

#include <locale>

namespace Samples
{
	std::ostringstream ClassicStream()
	{
		std::ostringstream out;
		out.imbue(std::locale::classic());
		out.precision(10);
		return out;
	}

	std::string Base64(const std::vector<std::uint8_t>& bytes)
	{
		constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string text;
		for (std::size_t index = 0; index < bytes.size(); index += 3)
		{
			const std::uint32_t value = (bytes[index] << 16) | (index + 1 < bytes.size() ? bytes[index + 1] << 8 : 0) |
				(index + 2 < bytes.size() ? bytes[index + 2] : 0);
			text += Alphabet[(value >> 18) & 63];
			text += Alphabet[(value >> 12) & 63];
			text += index + 1 < bytes.size() ? Alphabet[(value >> 6) & 63] : '=';
			text += index + 2 < bytes.size() ? Alphabet[value & 63] : '=';
		}
		return text;
	}
}
