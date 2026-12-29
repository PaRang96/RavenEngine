#include "Core/JobSystem.hpp"
#include "Raven/Core/Parallel.hpp"

#include <algorithm>
#include <chrono>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

namespace Raven
{
	namespace
	{
		// How long an idle worker spins before it sleeps. A count of PAUSE instructions varied with the core: 4,000
		// took about 160 us on the laptop's performance cores and 75 us on its efficiency cores. Spinning that long
		// cost 0.7-0.9 cores on the 50k field and slowed the main thread sharing a core with a spinning worker, with no
		// frame-time gain over this (docs/JobSystemDesign.md, CQ2-CORE-05 step 4).
		constexpr std::chrono::microseconds SpinTime{ 20 };
		// PAUSE instructions between clock reads, so reading the clock stays a small part of the spin.
		constexpr int PausesPerCheck = 8;
		// Sleeping workers a parallel loop's caller wakes itself; every worker that takes a job wakes one more while jobs
		// are left.
		constexpr std::uint32_t FirstWakes = 2;

		void Pause() noexcept
		{
#if defined(_M_X64) || defined(__x86_64__)
			_mm_pause();
#else
			std::this_thread::yield();
#endif
		}
	}

	std::uint32_t JobSystem::DefaultWorkerCount() noexcept
	{
		const auto hardware = std::thread::hardware_concurrency();
		return std::max<std::uint32_t>(hardware > 1 ? hardware - 1 : 1, 1);
	}

	JobSystem::JobSystem(std::uint32_t workers)
	{
		workers = std::max<std::uint32_t>(workers, 1);
		// Background jobs leave at least one worker for frame jobs.
		m_BackgroundLimit = std::max<std::uint32_t>(workers - 1, 1);
		m_Workers.reserve(workers);
		for (std::uint32_t index = 0; index < workers; ++index)
			m_Workers.emplace_back([this](std::stop_token stop) { Work(stop); });
	}

	JobSystem::~JobSystem()
	{
		for (auto& worker : m_Workers)
			worker.request_stop();
		m_Wake.notify_all();
		m_Workers.clear();
	}

	void JobSystem::Submit(Function function, void* context, std::uint32_t index, Priority priority)
	{
		std::uint32_t sleeping = 0;
		{
			std::lock_guard lock(m_Mutex);
			(priority == Priority::Frame ? m_Frame : m_Background).push_back({ function, context, index });
			if (priority == Priority::Frame)
				m_FrameQueued.fetch_add(1, std::memory_order_release);
			sleeping = m_Sleeping;
		}
		// Spinning workers see the job without a wake-up; only sleeping ones need one.
		if (sleeping > 0)
			m_Wake.notify_one();
	}

	void JobSystem::RunLoop(Loop& loop) noexcept
	{
		const Function help = [](void* context, std::uint32_t) noexcept
		{
			auto& joined = *static_cast<Loop*>(context);
			joined.Drain();
			if (joined.Helpers.fetch_sub(1, std::memory_order_acq_rel) == 1)
			{
				joined.Helpers.notify_all();
				joined.Done.store(true, std::memory_order_release);
			}
		};
		std::uint32_t queued = 0;
		std::uint32_t sleeping = 0;
		{
			std::lock_guard lock(m_Mutex);
			const auto wanted = std::min(loop.Count - 1, GetWorkerCount());
			try
			{
				for (; queued < wanted; ++queued)
					m_Frame.push_back({ help, &loop, queued });
			}
			catch (...)
			{
				// Out of memory: the helpers queued so far and this thread do the work.
			}
			loop.Helpers.store(queued, std::memory_order_relaxed);
			m_FrameQueued.fetch_add(queued, std::memory_order_release);
			sleeping = m_Sleeping;
		}
		// The workers wake the rest: each wake-up costs this thread several microseconds.
		for (auto wake = std::min({ queued, sleeping, FirstWakes }); wake > 0; --wake)
			m_Wake.notify_one();
		loop.Drain();
		// Every index is taken. Helpers still in the queue have nothing left to do, so they leave it.
		if (queued == 0)
			return;
		std::uint32_t unstarted = 0;
		{
			std::lock_guard lock(m_Mutex);
			unstarted = static_cast<std::uint32_t>(std::erase_if(m_Frame,
				[&](const Item& item) { return item.Context == &loop; }));
			m_FrameQueued.fetch_sub(unstarted, std::memory_order_relaxed);
		}
		if (unstarted != 0 && loop.Helpers.fetch_sub(unstarted, std::memory_order_acq_rel) == unstarted)
			return;
		// The rest are finishing their last index, which is usually shorter than going to sleep.
		for (const auto until = std::chrono::steady_clock::now() + SpinTime;
			loop.Helpers.load(std::memory_order_acquire) != 0 && std::chrono::steady_clock::now() < until;)
			for (int pause = 0; pause < PausesPerCheck; ++pause)
				Pause();
		for (auto left = loop.Helpers.load(std::memory_order_acquire); left != 0;
			left = loop.Helpers.load(std::memory_order_acquire))
			loop.Helpers.wait(left, std::memory_order_acquire);
		// The last helper is between its wake-up and Done for a few instructions at most.
		while (!loop.Done.load(std::memory_order_acquire))
			std::this_thread::yield();
	}

	bool JobSystem::TakeLocked(Item& item, bool background) noexcept
	{
		if (!m_Frame.empty())
		{
			item = m_Frame.front();
			m_Frame.pop_front();
			m_FrameQueued.fetch_sub(1, std::memory_order_relaxed);
			return true;
		}
		if (background && !m_Background.empty() && m_BackgroundRunning < m_BackgroundLimit)
		{
			item = m_Background.front();
			m_Background.pop_front();
			++m_BackgroundRunning;
			return true;
		}
		return false;
	}

	bool JobSystem::RunOne() noexcept
	{
		Item item;
		{
			if (m_FrameQueued.load(std::memory_order_acquire) == 0)
				return false;
			std::lock_guard lock(m_Mutex);
			if (!TakeLocked(item, false))
				return false;
		}
		item.Run(item.Context, item.Index);
		return true;
	}

	void JobSystem::Wait(const std::atomic<std::uint32_t>& counter) noexcept
	{
		for (;;)
		{
			const auto remaining = counter.load(std::memory_order_acquire);
			if (remaining == 0)
				return;
			// Help with queued frame jobs; when there are none, the rest are running on workers.
			if (!RunOne())
				counter.wait(remaining, std::memory_order_acquire);
		}
	}

	void JobSystem::Work(std::stop_token stop)
	{
		for (;;)
		{
			Item item;
			bool background = false;
			bool more = false;
			// Physics and layout submit many short jobs in bursts. Spinning briefly before sleeping
			// catches the next one without an operating-system wake-up (about 20 us on Windows).
			for (const auto until = std::chrono::steady_clock::now() + SpinTime;
				m_FrameQueued.load(std::memory_order_acquire) == 0 && !stop.stop_requested() &&
				std::chrono::steady_clock::now() < until;)
				for (int pause = 0; pause < PausesPerCheck; ++pause)
					Pause();
			{
				std::unique_lock lock(m_Mutex);
				++m_Sleeping;
				m_Wake.wait(lock, stop, [&]
				{
					return !m_Frame.empty() || (!m_Background.empty() && m_BackgroundRunning < m_BackgroundLimit);
				});
				--m_Sleeping;
				background = m_Frame.empty();
				// Owners wait for their own jobs before they are destroyed, so a stopping pool has none
				// that anyone still needs.
				if (!TakeLocked(item, true))
				{
					if (stop.stop_requested())
						return;
					continue;
				}
				more = !m_Frame.empty() && m_Sleeping > 0;
			}
			if (more)
				m_Wake.notify_one();
			const auto start = background ? std::chrono::steady_clock::time_point{} : std::chrono::steady_clock::now();
			item.Run(item.Context, item.Index);
			if (!background)
				m_FrameJobTime.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(
					std::chrono::steady_clock::now() - start).count(), std::memory_order_relaxed);
			if (background)
			{
				{
					std::lock_guard lock(m_Mutex);
					--m_BackgroundRunning;
				}
				// A background slot opened; a waiting worker may take the next one.
				m_Wake.notify_one();
			}
		}
	}

	void ParallelWork::Run(std::uint32_t count, void (*run)(void* context, std::uint32_t index) noexcept, void* context)
		const noexcept
	{
		if (!m_Jobs)
		{
			for (std::uint32_t index = 0; index < count; ++index)
				run(context, index);
			return;
		}
		m_Jobs->ParallelFor(count, [&](std::uint32_t index) noexcept { run(context, index); });
	}
}
