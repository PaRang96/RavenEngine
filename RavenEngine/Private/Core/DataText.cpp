#include "Core/DataText.hpp"

#include "Raven/Core/Files.hpp"

#include <span>

namespace Raven::DataText
{
	std::string ReadFile(const std::filesystem::path& path)
	{
		const auto bytes = Files::ReadBinary(path, MaxFileBytes);
		return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	void WriteFile(const std::filesystem::path& path, std::string_view text)
	{
		Files::WriteAtomic(path, std::as_bytes(std::span(text.data(), text.size())));
	}

	std::size_t FindInvalidUtf8(std::string_view text) noexcept
	{
		const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
		const std::size_t size = text.size();
		std::size_t index = 0;
		while (index < size)
		{
			const unsigned char lead = bytes[index];
			if (lead < 0x80)
			{
				++index;
				continue;
			}
			std::size_t length = 0;
			unsigned char low = 0x80;
			unsigned char high = 0xBF;
			if (lead >= 0xC2 && lead <= 0xDF) length = 2;
			else if (lead == 0xE0) { length = 3; low = 0xA0; }
			else if (lead == 0xED) { length = 3; high = 0x9F; }
			else if (lead >= 0xE1 && lead <= 0xEF) length = 3;
			else if (lead == 0xF0) { length = 4; low = 0x90; }
			else if (lead == 0xF4) { length = 4; high = 0x8F; }
			else if (lead >= 0xF1 && lead <= 0xF3) length = 4;
			else return index;
			if (size - index < length)
				return index;
			// Only the second byte has a narrowed range; the rest are plain continuation bytes.
			if (bytes[index + 1] < low || bytes[index + 1] > high)
				return index;
			for (std::size_t next = 2; next < length; ++next)
				if ((bytes[index + next] & 0xC0) != 0x80)
					return index;
			index += length;
		}
		return size;
	}

	std::uint32_t ColumnOf(std::string_view text, std::size_t lineStart, std::size_t offset) noexcept
	{
		std::uint32_t column = 1;
		for (std::size_t index = lineStart; index < offset && index < text.size(); ++index)
			if ((static_cast<unsigned char>(text[index]) & 0xC0) != 0x80)
				++column;
		return column;
	}

	Position Locate(std::string_view text, std::size_t offset) noexcept
	{
		Position position;
		std::size_t lineStart = 0;
		for (std::size_t index = 0; index < offset && index < text.size(); ++index)
			if (text[index] == '\n')
			{
				++position.Line;
				lineStart = index + 1;
			}
		position.Column = ColumnOf(text, lineStart, offset);
		return position;
	}
}
