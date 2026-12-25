#include "Platform/PlatformFiles.hpp"

#include "Raven/Core/Log.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <format>
#include <poll.h>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <unistd.h>
#include <vector>
#include <sys/inotify.h>

namespace Raven::Platform
{
	namespace
	{
		constexpr std::uint32_t WatchEvents = IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE |
			IN_DELETE | IN_ATTRIB | IN_MOVED_FROM | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT;
		constexpr std::uint32_t DirectoryWatchFlags = WatchEvents | IN_ONLYDIR | IN_DONT_FOLLOW;
		constexpr std::uint32_t ChangeEvents = IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE |
			IN_DELETE | IN_ATTRIB | IN_MOVED_FROM | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT;
		constexpr auto StopCheckInterval = std::chrono::milliseconds(50);

		bool IsWithin(const std::filesystem::path& path, const std::filesystem::path& parent)
		{
			const auto relative = path.lexically_relative(parent);
			return path == parent || (!relative.empty() && *relative.begin() != "..");
		}
	}

	struct DirectoryWatch::Impl
	{
		struct Root
		{
			std::filesystem::path Path;
			bool Subtree = false;
			bool Enabled = true;
			bool FailureReported = false;
		};

		struct Folder
		{
			std::filesystem::path Path;
			std::unordered_set<std::size_t> Roots;
		};

		int Descriptor = -1; // init to invalid descriptor
		bool Available = false;
		std::vector<Root> Roots;
		std::unordered_map<int, Folder> Folders;
		std::unordered_map<std::string, int> FolderDescriptors;

		~Impl()
		{
			if (Descriptor >= 0)
				close(Descriptor);
		}

		void UpdateAvailability() noexcept
		{
			Available = Descriptor >= 0 && !Folders.empty();
		}

		void RemoveRoot(std::size_t root)
		{
			for (auto folder = Folders.begin(); folder != Folders.end();)
			{
				folder->second.Roots.erase(root);
				if (!folder->second.Roots.empty())
				{
					++folder;
					continue;
				}
				const auto key = folder->second.Path.string();
				const int descriptor = folder->first;
				inotify_rm_watch(Descriptor, descriptor);
				auto byPath = FolderDescriptors.find(key);
				if (byPath != FolderDescriptors.end() && byPath->second == descriptor)
					FolderDescriptors.erase(byPath);
				folder = Folders.erase(folder);
			}
			UpdateAvailability();
		}

		void DisableRoot(std::size_t root, int error, std::string_view operation)
		{
			auto& entry = Roots[root];
			if (!entry.FailureReported)
			{
				const std::error_code detail(error, std::generic_category());
				Log(LogLevel::Warning, std::format("Linux directory watch for '{}' failed while {}; "
					"falling back to polling: {}", entry.Path.string(), operation, detail.message()));
				entry.FailureReported = true;
			}
			entry.Enabled = false;
			RemoveRoot(root);
		}

		bool AddFolder(std::size_t root, const std::filesystem::path& path)
		{
			if (!Roots[root].Enabled)
				return false;
			const auto normalized = path.lexically_normal();
			const auto key = normalized.string();
			if (auto existing = FolderDescriptors.find(key); existing != FolderDescriptors.end())
			{
				Folders.at(existing->second).Roots.insert(root);
				return true;
			}

			const int descriptor = inotify_add_watch(Descriptor, key.c_str(), DirectoryWatchFlags);
			if (descriptor < 0)
			{
				const int error = errno;
				DisableRoot(root, error, "adding a folder watch");
				return false;
			}

			auto [folder, inserted] = Folders.try_emplace(descriptor, Folder{ normalized, {} });
			if (!inserted)
			{
				FolderDescriptors.erase(folder->second.Path.string());
				folder->second.Path = normalized;
			}
			folder->second.Roots.insert(root);
			FolderDescriptors.insert_or_assign(key, descriptor);
			UpdateAvailability();
			return true;
		}

		bool AddTree(std::size_t root, const std::filesystem::path& path, bool recursive)
		{
			if (!AddFolder(root, path) || !recursive || !Roots[root].Enabled)
				return Roots[root].Enabled;

			std::error_code error;
			std::filesystem::recursive_directory_iterator folder(path, error);
			if (error)
			{
				DisableRoot(root, error.value(), "enumerating subfolders");
				return false;
			}
			const std::filesystem::recursive_directory_iterator end;
			while (folder != end)
			{
				if (folder->is_symlink(error))
				{
					if (error)
					{
						DisableRoot(root, error.value(), "checking a subfolder");
						return false;
					}
					folder.disable_recursion_pending();
				}
				else if (folder->is_directory(error))
				{
					if (error)
					{
						DisableRoot(root, error.value(), "checking a subfolder");
						return false;
					}
					if (!AddFolder(root, folder->path()))
						return false;
				}
				folder.increment(error);
				if (error)
				{
					DisableRoot(root, error.value(), "enumerating subfolders");
					return false;
				}
			}
			return true;
		}

		void RemoveTree(std::size_t root, const std::filesystem::path& path)
		{
			for (auto folder = Folders.begin(); folder != Folders.end();)
			{
				if (!folder->second.Roots.contains(root) || !IsWithin(folder->second.Path, path))
				{
					++folder;
					continue;
				}
				folder->second.Roots.erase(root);
				if (!folder->second.Roots.empty())
				{
					++folder;
					continue;
				}
				const auto key = folder->second.Path.string();
				const int descriptor = folder->first;
				inotify_rm_watch(Descriptor, descriptor);
				auto byPath = FolderDescriptors.find(key);
				if (byPath != FolderDescriptors.end() && byPath->second == descriptor)
					FolderDescriptors.erase(byPath);
				folder = Folders.erase(folder);
			}
			UpdateAvailability();
		}

		void RemoveDescriptor(int descriptor)
		{
			auto folder = Folders.find(descriptor);
			if (folder == Folders.end())
				return;
			const auto key = folder->second.Path.string();
			auto byPath = FolderDescriptors.find(key);
			if (byPath != FolderDescriptors.end() && byPath->second == descriptor)
				FolderDescriptors.erase(byPath);
			Folders.erase(folder);
			UpdateAvailability();
		}

		bool ProcessEvent(const inotify_event& event)
		{
			if (event.mask & IN_Q_OVERFLOW)
				return true;

			auto folder = Folders.find(event.wd);
			if (folder == Folders.end())
				return false;
			const auto path = folder->second.Path;
			const auto roots = std::vector<std::size_t>(folder->second.Roots.begin(), folder->second.Roots.end());
			bool changed = (event.mask & ChangeEvents) != 0;

			if ((event.mask & IN_ISDIR) && event.len && (event.mask & (IN_CREATE | IN_MOVED_TO)))
			{
				const auto child = path / event.name;
				for (const auto root : roots)
					if (Roots[root].Enabled && Roots[root].Subtree)
						AddTree(root, child, true);
			}
			if ((event.mask & IN_ISDIR) && event.len && (event.mask & (IN_DELETE | IN_MOVED_FROM)))
			{
				const auto child = path / event.name;
				for (const auto root : roots)
					if (Roots[root].Enabled && Roots[root].Subtree)
						RemoveTree(root, child);
			}
			if (event.mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT))
			{
				for (const auto root : roots)
				{
					if (!Roots[root].Enabled)
						continue;
					if (Roots[root].Path == path)
						DisableRoot(root, ENOENT, "watching the root folder");
					else
						RemoveTree(root, path);
				}
			}
			if (event.mask & IN_IGNORED)
				RemoveDescriptor(event.wd);
			return changed;
		}

		bool ReadEvents()
		{
			alignas(inotify_event) std::array<char, 64 * 1024> buffer{};
			bool changed = false;
			for (;;)
			{
				const auto count = read(Descriptor, buffer.data(), buffer.size());
				if (count < 0)
				{
					if (errno == EINTR)
						continue;
					if (errno == EAGAIN || errno == EWOULDBLOCK)
						return changed;
					const int error = errno;
					Log(LogLevel::Warning, std::format("Linux directory watch failed while reading events; "
						"falling back to polling: {}", std::error_code(error, std::generic_category()).message()));
					Available = false;
					return true;
				}
				if (count == 0)
					return changed;

				std::size_t offset = 0;
				const auto bytes = static_cast<std::size_t>(count);
				while (offset + sizeof(inotify_event) <= bytes)
				{
					const auto* event = reinterpret_cast<const inotify_event*>(buffer.data() + offset);
					if (offset + sizeof(inotify_event) + event->len > bytes)
						break;
					changed |= ProcessEvent(*event);
					offset += sizeof(inotify_event) + event->len;
				}
			}
		}
	};

	DirectoryWatch::DirectoryWatch(std::span<const WatchDirectory> directories)
		: m_Impl(std::make_unique<Impl>())
	{
		if (directories.empty())
			return;
		auto& impl = *m_Impl;
		impl.Descriptor = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (impl.Descriptor < 0)
		{
			const int error = errno;
			Log(LogLevel::Warning, std::format("Cannot initialize Linux directory watch; falling back to polling: {}",
				std::error_code(error, std::generic_category()).message()));
			return;
		}

		impl.Roots.reserve(directories.size());
		for (const auto& directory : directories)
			impl.Roots.push_back({ directory.Path.lexically_normal(), directory.Subtree });

		for (std::size_t root = 0; root < impl.Roots.size(); ++root)
			impl.AddTree(root, impl.Roots[root].Path, impl.Roots[root].Subtree);
		impl.UpdateAvailability();
	}

	DirectoryWatch::~DirectoryWatch() = default;

	bool DirectoryWatch::IsAvailable() const noexcept
	{
		return m_Impl->Available;
	}

	bool DirectoryWatch::Wait(std::stop_token stop, std::chrono::milliseconds timeout)
	{
		auto& impl = *m_Impl;
		const auto deadline = std::chrono::steady_clock::now() + std::max(timeout, std::chrono::milliseconds::zero());
		for (;;)
		{
			if (stop.stop_requested())
				return false;
			const auto now = std::chrono::steady_clock::now();
			if (now >= deadline)
				return false;
			const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
			const auto wait = std::min(remaining, StopCheckInterval);
			pollfd descriptor{ impl.Available ? impl.Descriptor : -1, POLLIN, 0 };
			const int result = poll(&descriptor, 1, static_cast<int>(wait.count()));
			if (result < 0)
			{
				if (errno == EINTR)
					continue;
				const int error = errno;
				Log(LogLevel::Warning, std::format("Linux directory watch failed while waiting; "
					"falling back to polling: {}", std::error_code(error, std::generic_category()).message()));
				impl.Available = false;
				return true;
			}
			if (result == 0)
				continue;
			if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL))
			{
				Log(LogLevel::Warning, "Linux directory watch descriptor failed; falling back to polling");
				impl.Available = false;
				return true;
			}
			if (descriptor.revents & POLLIN)
				return impl.ReadEvents();
		}
	}
}
