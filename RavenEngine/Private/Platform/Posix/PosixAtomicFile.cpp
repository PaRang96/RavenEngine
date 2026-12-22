#include "Platform/PlatformFiles.hpp"
#include "Platform/Posix/PosixError.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>

namespace Raven::Platform
{
	namespace
	{
		// Owns one file descriptor opened for flushing.
		class FlushDescriptor
		{
		public:
			FlushDescriptor(const std::filesystem::path& path, int flags, const char* operation)
				: m_Value(open(path.c_str(), flags | O_CLOEXEC))
			{
				if (m_Value < 0)
					ThrowErrno(operation);
			}
			~FlushDescriptor() { close(m_Value); }
			FlushDescriptor(const FlushDescriptor&) = delete;
			FlushDescriptor& operator=(const FlushDescriptor&) = delete;
			int Get() const noexcept { return m_Value; }

		private:
			int m_Value;
		};

		// Pushes a file's contents to the disk itself and returns false if that failed. On macOS fsync
		// only reaches the drive's cache, so F_FULLFSYNC is asked for first; only a file system without
		// it (a network share) falls back to fsync, so a real write error fails the save.
		bool FlushToDisk(int descriptor) noexcept
		{
#if defined(__APPLE__)
			while (true)
			{
				if (fcntl(descriptor, F_FULLFSYNC) == 0)
					return true;
				if (errno == ENOTSUP || errno == ENOTTY || errno == EINVAL)
					break;
				if (errno != EINTR)
					return false;
			}
#endif
			while (fsync(descriptor) != 0)
				if (errno != EINTR)
					return false;
			return true;
		}
	}

	void ReplaceSavedFile(const std::filesystem::path& temporary, const std::filesystem::path& target)
	{
		// The new contents reach the disk before the rename, so a power loss right after a save
		// leaves the old file or the new one, never an empty one.
		{
			const FlushDescriptor file(temporary, O_RDONLY, "Open saved file to flush");
			if (!FlushToDisk(file.Get()))
				ThrowErrno("Flush saved file");
		}
		if (std::rename(temporary.c_str(), target.c_str()) != 0)
			ThrowErrno("Replace saved file");
		// Flushing the folder makes the rename itself durable, as MOVEFILE_WRITE_THROUGH does on
		// Windows. The save has already happened, and a crash before the folder reaches the disk
		// still leaves the old file or the new one, so a failure here is not reported.
		auto directory = target.parent_path();
		if (directory.empty())
			directory = ".";
		const int parent = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (parent >= 0)
		{
			static_cast<void>(FlushToDisk(parent));
			close(parent);
		}
	}
}
