#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

// Writing glTF files as text with one embedded buffer, for the test characters SamplesTool makes.
namespace Samples
{
	// Writes numbers the same on every computer.
	std::ostringstream ClassicStream();
	std::string Base64(const std::vector<std::uint8_t>& bytes);

	// glTF's binary data, one buffer view per accessor.
	struct GltfBuffer
	{
		std::vector<std::uint8_t> Bytes;
		std::ostringstream Views = ClassicStream();
		std::ostringstream Accessors = ClassicStream();
		int Count = 0;

		template<typename Value>
		int Add(const std::vector<Value>& values, int componentType, const char* type, std::size_t count,
			const std::string& extra = {})
		{
			while (Bytes.size() % 4 != 0)
				Bytes.push_back(0);
			const auto offset = Bytes.size();
			Bytes.resize(offset + values.size() * sizeof(Value));
			std::memcpy(Bytes.data() + offset, values.data(), values.size() * sizeof(Value));
			Views << (Count ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << offset << ",\"byteLength\":"
				<< values.size() * sizeof(Value) << "}";
			Accessors << (Count ? "," : "") << "{\"bufferView\":" << Count << ",\"componentType\":" << componentType
				<< ",\"count\":" << count << ",\"type\":\"" << type << "\"" << extra << "}";
			return Count++;
		}
	};

	inline constexpr int GltfFloat = 5126, GltfUnsignedByte = 5121, GltfUnsignedShort = 5123;
}
