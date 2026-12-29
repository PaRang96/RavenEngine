#pragma once

#include "Raven/Core/Api.hpp"

#include <atomic>
#include <cstdint>
#include <exception>

namespace Raven
{
	class JobSystem;

	// The engine's shared workers, lent to a game system for one synchronous update (docs/JobSystemDesign.md, "Game
	// systems"). A body runs on several threads at once, so it may write only what no other index touches and read
	// only what no index writes; it may not use Commands, Random, Ui, Services, the input objects or physics queries.
	// What it finds goes into a list per index (or per view run), merged in index order afterwards, so the result is
	// the same whatever thread ran what.
	class ParallelWork
	{
	public:
		ParallelWork() = default;
		explicit ParallelWork(JobSystem* jobs) noexcept : m_Jobs(jobs) {}

		// Runs body(index) for every index below count, on the calling thread and the workers that join in time, and
		// returns when all have finished. After a body throws, the indices not yet started are skipped, and the first
		// exception is rethrown here.
		template<typename Body>
		void For(std::uint32_t count, const Body& body) const
		{
			struct Shared
			{
				const Body* Run;
				std::atomic<bool> Failed{ false };
				std::atomic_flag Taken;
				std::exception_ptr Error;
			} shared{ &body };
			Run(count, [](void* context, std::uint32_t index) noexcept
			{
				auto& shared = *static_cast<Shared*>(context);
				if (shared.Failed.load(std::memory_order_relaxed))
					return;
				try
				{
					(*shared.Run)(index);
				}
				catch (...)
				{
					if (!shared.Taken.test_and_set(std::memory_order_acq_rel))
						shared.Error = std::current_exception();
					shared.Failed.store(true, std::memory_order_release);
				}
			}, &shared);
			if (shared.Error)
				std::rethrow_exception(shared.Error);
		}

	private:
		RAVEN_API void Run(std::uint32_t count, void (*run)(void* context, std::uint32_t index) noexcept, void* context)
			const noexcept;

		JobSystem* m_Jobs = nullptr;
	};
}
