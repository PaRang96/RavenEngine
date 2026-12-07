#include "Platform/PlatformRandom.hpp"

#include <Security/SecRandom.h>

#include <stdexcept>
#include <string>

namespace Raven::Platform
{
	void FillRandomBytes(std::span<std::uint8_t> bytes)
	{
		if (bytes.empty())
			return;

		const int status = SecRandomCopyBytes(kSecRandomDefault, bytes.size(), bytes.data());
		if (status != errSecSuccess)
			throw std::runtime_error("SecRandomCopyBytes failed with status " + std::to_string(status));
	}
}
