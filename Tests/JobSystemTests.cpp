// The shared workers' parallel loop (docs/JobSystemDesign.md): every index runs once and before the loop returns, also
// from several threads at once, inside another loop, and while workers fall asleep and wake.

#include "../RavenEngine/Private/Core/JobSystem.hpp"
#include "Support/Check.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

namespace RavenTests
{
	using Raven::JobSystem;

	// False when an index ran twice, never, or after its loop returned: the counts are not atomic, so a race shows too.
	bool LoopsRunOnce(JobSystem& jobs, std::uint32_t loops)
	{
		std::vector<std::uint32_t> runs;
		for (std::uint32_t loop = 0; loop < loops; ++loop)
		{
			runs.assign(loop % 67, 0);
			jobs.ParallelFor(loop % 67, [&](std::uint32_t index) noexcept { ++runs[index]; });
			for (const auto times : runs)
				if (times != 1)
					return false;
			// Long enough for idle workers to stop spinning and sleep.
			if (loop % 512 == 0)
				std::this_thread::sleep_for(std::chrono::microseconds(100));
		}
		return true;
	}

	void CheckJobSystem(std::uint32_t workers)
	{
		constexpr std::uint32_t BackgroundJobs = 200;
		std::atomic<std::uint32_t> background = 0;
		JobSystem jobs(workers);
		for (std::uint32_t job = 0; job < BackgroundJobs; ++job)
			jobs.Submit([](void* counter, std::uint32_t) noexcept
			{
				static_cast<std::atomic<std::uint32_t>*>(counter)->fetch_add(1);
			}, &background, 0, JobSystem::Priority::Background);
		RAVEN_CHECK(LoopsRunOnce(jobs, 4000));

		std::atomic<std::uint32_t> nested = 0;
		jobs.ParallelFor(40, [&](std::uint32_t) noexcept
		{
			jobs.ParallelFor(25, [&](std::uint32_t) noexcept { nested.fetch_add(1, std::memory_order_relaxed); });
		});
		RAVEN_CHECK(nested == 1000);

		std::atomic<std::uint32_t> passed = 0;
		{
			std::vector<std::jthread> callers;
			for (int caller = 0; caller < 3; ++caller)
				callers.emplace_back([&] { passed += LoopsRunOnce(jobs, 2000) ? 1 : 0; });
		}
		RAVEN_CHECK(passed == 3);
		while (background != BackgroundJobs)
			std::this_thread::yield();
	}
}

int main()
{
	return RavenTests::Run("JobSystemTests", []
	{
		for (const std::uint32_t workers : { 1u, 3u, Raven::JobSystem::DefaultWorkerCount() })
			RavenTests::CheckJobSystem(workers);
	});
}
