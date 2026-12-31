#pragma once

#include <bit>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

// Values in the engine's binary files, written and read as the machine holds them. Every supported platform is
// little-endian, which each file's layout assumes. Each format keeps its own layout; these only move the bytes.
namespace Raven::ByteFormat
{
	static_assert(std::endian::native == std::endian::little, "The engine's binary files are little-endian");

	template <typename T>
	void Append(std::vector<std::byte>& bytes, const T& value)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		const auto* data = reinterpret_cast<const std::byte*>(&value);
		bytes.insert(bytes.end(), data, data + sizeof(T));
	}

	// Takes a value from the front of `bytes`; false, taking nothing, when too few are left.
	template <typename T>
	bool Take(std::span<const std::byte>& bytes, T& value) noexcept
	{
		static_assert(std::is_trivially_copyable_v<T>);
		if (bytes.size() < sizeof(T))
			return false;
		std::memcpy(&value, bytes.data(), sizeof(T));
		bytes = bytes.subspan(sizeof(T));
		return true;
	}
}
