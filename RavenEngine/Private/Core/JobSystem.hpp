#pragma once

#include "Raven/Core/Api.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace Raven
{
	// The engine's shared compute workers (docs/JobSystemDesign.md). One pool per host, owned by the
	// Application and passed to the subsystems that use it. Every frame: the world-transform pass's large
	// depth buckets (Scene), the render-world sync (RenderWorld), Jolt (through JoltJobs), and text shaping
	// and layout. In the background: glyph generation and asset loads (AssetStore), whose file reads may
	// block a worker; the background limit below keeps a worker free for frame jobs all the same. Work that
	// waits indefinitely (file watching, the game build, the audio device) keeps its own threads.
	//
	// Two priorities:
	// - Frame jobs: work the current frame waits for. Workers take them first, and the waiting thread runs
	//   queued jobs itself instead of idling.
	// - Background jobs: work nothing waits for this frame. They never occupy every worker, so a frame job
	//   always finds one free.
	class JobSystem
	{
	public:
		using Function = void (*)(void* context, std::uint32_t index) noexcept;
		enum class Priority : std::uint8_t { Frame, Background };

		// The CPU count minus one for the main thread, at least one.
		RAVEN_API static std::uint32_t DefaultWorkerCount() noexcept;

		RAVEN_API explicit JobSystem(std::uint32_t workers = DefaultWorkerCount());
		RAVEN_API ~JobSystem();
		JobSystem(const JobSystem&) = delete;
		JobSystem& operator=(const JobSystem&) = delete;

		std::uint32_t GetWorkerCount() const noexcept { return static_cast<std::uint32_t>(m_Workers.size()); }
		// Nanoseconds the workers have spent running frame jobs since the pool started, for the frame trace's balance of
		// work between the threads and the GPU (docs/CrowdsDesign.md, section 19). The calling thread's share is not in it.
		std::int64_t GetFrameJobTime() const noexcept { return m_FrameJobTime.load(std::memory_order_relaxed); }

		// Queues function(context, index). Completion is the caller's to track.
		RAVEN_API void Submit(Function function, void* context, std::uint32_t index = 0,
			Priority priority = Priority::Frame);
		// Runs one queued frame job on the calling thread; false when there was none.
		RAVEN_API bool RunOne() noexcept;

		// Runs body(index) for every index below count, on the calling thread and the workers that join in time, and
		// returns when all have finished. The caller never waits for a worker that has not started, so a short loop
		// costs little more than running it alone. The body must not throw.
		template <typename Body>
		void ParallelFor(std::uint32_t count, const Body& body)
		{
			static_assert(std::is_nothrow_invocable_v<const Body&, std::uint32_t>, "ParallelFor bodies must be noexcept");
			if (count <= 1 || m_Workers.empty())
			{
				for (std::uint32_t index = 0; index < count; ++index)
					body(index);
				return;
			}
			Loop loop;
			loop.Body = &body;
			loop.Run = [](const void* context, std::uint32_t index) noexcept { (*static_cast<const Body*>(context))(index); };
			loop.Count = count;
			RunLoop(loop);
		}

		// Returns once counter reaches zero, running queued frame jobs meanwhile.
		RAVEN_API void Wait(const std::atomic<std::uint32_t>& counter) noexcept;

	private:
		struct Item
		{
			Function Run = nullptr;
			void* Context = nullptr;
			std::uint32_t Index = 0;
		};

		// One ParallelFor, on its caller's stack. Every thread in it takes the next index until none is left.
		struct Loop
		{
			const void* Body = nullptr;
			void (*Run)(const void* body, std::uint32_t index) noexcept = nullptr;
			std::uint32_t Count = 0;
			std::atomic<std::uint32_t> Next{ 0 };
			// Queued or running helpers. The last one to finish sets Done, its last touch of the loop.
			std::atomic<std::uint32_t> Helpers{ 0 };
			std::atomic<bool> Done{ false };

			void Drain() noexcept
			{
				for (auto index = Next.fetch_add(1, std::memory_order_relaxed); index < Count;
					index = Next.fetch_add(1, std::memory_order_relaxed))
					Run(Body, index);
			}
		};

		RAVEN_API void RunLoop(Loop& loop) noexcept;
		void Work(std::stop_token stop);
		bool TakeLocked(Item& item, bool background) noexcept;

		std::mutex m_Mutex;
		std::condition_variable_any m_Wake;
		std::deque<Item> m_Frame;
		std::deque<Item> m_Background;
		std::uint32_t m_BackgroundRunning = 0;
		std::uint32_t m_Sleeping = 0;
		// Frame jobs waiting in the queue, readable without the lock by spinning workers and helpers.
		std::atomic<std::uint32_t> m_FrameQueued{ 0 };
		std::uint32_t m_BackgroundLimit = 1;
		std::atomic<std::int64_t> m_FrameJobTime{ 0 };
		// Declared last: workers stop and join before the queues they read are destroyed.
		std::vector<std::jthread> m_Workers;
	};
}
