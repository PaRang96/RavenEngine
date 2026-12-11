#include "Platform/PlatformRandom.hpp"

#include <sys/random.h>

#include <cerrno>
#include <stdexcept>
#include <system_error>

namespace Raven::Platform
{
	void FillRandomBytes(std::span<std::uint8_t> bytes)
	{
		// getrandom blocks only until the kernel's pool is first seeded, and may return fewer bytes than asked
		// or be interrupted by a signal; both are retried.
		std::size_t filled = 0;
		while (filled < bytes.size())
		{
			const ssize_t count = getrandom(bytes.data() + filled, bytes.size() - filled, 0);
			if (count < 0)
			{
				if (errno == EINTR)
					continue;
				throw std::system_error(errno, std::generic_category(), "getrandom failed");
			}
			filled += static_cast<std::size_t>(count);
		}
	}
}
