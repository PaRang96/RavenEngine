#include "Platform/PlatformFiles.hpp"

#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

// The macOS directory watch: one FSEvents stream over every watched folder, delivered on a private
// serial queue. Like the Windows change notifications, an event is only a wake-up; the reload service
// still compares what it reads (docs/HotReloadDesign.md). FSEvents always watches a whole tree, so a
// folder watched without its subtree ignores events below its direct children.
namespace Raven::Platform
{
	namespace
	{
		// How long FSEvents gathers further changes after the first, which it delivers at once
		// (kFSEventStreamCreateFlagNoDefer). Short against the reload service's settle times.
		constexpr CFTimeInterval Latency = 0.02;

		template<typename T>
		struct CfRelease
		{
			void operator()(T value) const noexcept
			{
				if (value)
					CFRelease(value);
			}
		};

		// Event paths are real paths (/private/var, not /var), so folders are compared in that form.
		std::filesystem::path RealPath(const std::filesystem::path& path)
		{
			std::error_code error;
			auto real = std::filesystem::canonical(path, error);
			return error ? path.lexically_normal() : real;
		}
	}

	struct DirectoryWatch::Impl
	{
		struct Folder
		{
			std::string Path;
			bool Subtree = false;
		};

		std::vector<Folder> Folders;
		dispatch_queue_t Queue = nullptr;
		FSEventStreamRef Stream = nullptr;
		bool Available = false;

		std::mutex Mutex;
		std::condition_variable_any Changed;
		bool Pending = false;

		~Impl()
		{
			if (Stream)
			{
				if (Queue)
				{
					FSEventStreamStop(Stream);
					FSEventStreamInvalidate(Stream);
					// Drains a callback still running on the queue before this object goes.
					dispatch_sync_f(Queue, nullptr, [](void*) {});
				}
				FSEventStreamRelease(Stream);
			}
			if (Queue)
				dispatch_release(Queue);
		}

		// Whether a change at `path` concerns a watched folder.
		bool Concerns(std::string_view path) const noexcept
		{
			for (const auto& folder : Folders)
			{
				if (!path.starts_with(folder.Path))
					continue;
				const auto rest = path.substr(folder.Path.size());
				if (rest.empty())
					return true;
				if (rest.front() != '/')
					continue;
				// Without the subtree, only the folder's direct children (and the folder itself) count.
				if (folder.Subtree || rest.find('/', 1) == std::string_view::npos)
					return true;
			}
			return false;
		}

		static void OnEvents(ConstFSEventStreamRef, void* context, size_t count, void* paths,
			const FSEventStreamEventFlags* flags, const FSEventStreamEventId*) noexcept
		{
			auto& self = *static_cast<Impl*>(context);
			const auto* names = static_cast<const char* const*>(paths);
			bool relevant = false;
			for (size_t index = 0; index < count && !relevant; ++index)
			{
				// Dropped or coalesced history means changes went unreported: wake so the caller rescans.
				constexpr FSEventStreamEventFlags lost = kFSEventStreamEventFlagMustScanSubDirs |
					kFSEventStreamEventFlagUserDropped | kFSEventStreamEventFlagKernelDropped |
					kFSEventStreamEventFlagRootChanged;
				relevant = (flags[index] & lost) != 0 || self.Concerns(names[index]);
			}
			if (!relevant)
				return;
			{
				const std::scoped_lock lock(self.Mutex);
				self.Pending = true;
			}
			self.Changed.notify_all();
		}
	};

	DirectoryWatch::DirectoryWatch(std::span<const WatchDirectory> directories)
		: m_Impl(std::make_unique<Impl>())
	{
		if (directories.empty())
			return;
		auto& impl = *m_Impl;
		const std::unique_ptr<std::remove_pointer_t<CFMutableArrayRef>, CfRelease<CFMutableArrayRef>> paths(
			CFArrayCreateMutable(kCFAllocatorDefault, static_cast<CFIndex>(directories.size()), &kCFTypeArrayCallBacks));
		if (!paths)
			return;
		for (const auto& directory : directories)
		{
			auto real = RealPath(directory.Path).string();
			while (real.size() > 1 && real.back() == '/')
				real.pop_back();
			const std::unique_ptr<std::remove_pointer_t<CFStringRef>, CfRelease<CFStringRef>> path(
				CFStringCreateWithFileSystemRepresentation(kCFAllocatorDefault, real.c_str()));
			if (!path)
				return;
			CFArrayAppendValue(paths.get(), path.get());
			impl.Folders.push_back({ std::move(real), directory.Subtree });
		}

		FSEventStreamContext context{ 0, &impl, nullptr, nullptr, nullptr };
		impl.Stream = FSEventStreamCreate(kCFAllocatorDefault, &Impl::OnEvents, &context, paths.get(),
			kFSEventStreamEventIdSinceNow, Latency, kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
		if (!impl.Stream)
			return;
		impl.Queue = dispatch_queue_create("com.raven.directory-watch", DISPATCH_QUEUE_SERIAL);
		if (!impl.Queue)
			return;
		FSEventStreamSetDispatchQueue(impl.Stream, impl.Queue);
		impl.Available = FSEventStreamStart(impl.Stream);
	}

	DirectoryWatch::~DirectoryWatch() = default;

	bool DirectoryWatch::IsAvailable() const noexcept
	{
		return m_Impl->Available;
	}

	bool DirectoryWatch::Wait(std::stop_token stop, std::chrono::milliseconds timeout)
	{
		auto& impl = *m_Impl;
		std::unique_lock lock(impl.Mutex);
		if (!impl.Available)
		{
			impl.Changed.wait_for(lock, stop, timeout, [] { return false; });
			return false;
		}
		if (!impl.Changed.wait_for(lock, stop, timeout, [&impl] { return impl.Pending; }))
			return false;
		impl.Pending = false;
		return true;
	}
}
