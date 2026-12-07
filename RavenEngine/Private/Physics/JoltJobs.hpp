#pragma once

// Jolt's jobs on the engine's shared workers (docs/JobSystemDesign.md). Jolt stays unmodified: this
// implements its public JobSystemWithBarrier interface, the extension point Jolt documents for
// engines with their own job systems.
//
// Jolt is built without exceptions, and these jobs may run inline on the host thread. So every Raven
// path that a Jolt frame can reach (listeners, the debug renderer, trace and assert hooks, the
// character grid, body filters) is noexcept: a failure there stops the process the same way on a
// worker and on the host thread, instead of unwinding through Jolt and leaving its locks held
// (review amendment, AA2-RT-04).
#include <Jolt/Jolt.h>

#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>

#include <atomic>
#include <cstdint>

namespace Raven
{
	class JobSystem;
}

namespace Raven::Physics
{
	class JoltJobs final : public JPH::JobSystemWithBarrier
	{
	public:
		JoltJobs(Raven::JobSystem& jobs, JPH::uint maxJobs, JPH::uint maxBarriers);
		// Runs or waits out every entry this queued on the shared workers. A job that a barrier's waiting
		// thread already ran leaves its queue entry behind, still holding a reference; that entry's Release
		// calls FreeJob, so it must finish before the pool and this object are gone. The shared workers
		// outlive the physics world, which drops its Jolt world on Clear and on destruction.
		~JoltJobs() override;
		JoltJobs(const JoltJobs&) = delete;
		JoltJobs& operator=(const JoltJobs&) = delete;

		// Jolt calls these from inside a frame and its interface has no way to report a failure, so they are
		// noexcept like the other Jolt-reachable paths: the only possible failure, running out of memory while
		// queueing, ends the process through std::terminate and the crash report.
		int GetMaxConcurrency() const noexcept override;
		JobHandle CreateJob(const char* name, JPH::ColorArg color, const JobFunction& function,
			JPH::uint32 dependencies = 0) noexcept override;
		void CreateJobs(const char* name, JPH::ColorArg color, const JobFunction& function, JobHandle* jobs,
			JPH::uint32 count, JPH::uint32 dependencies = 0) noexcept override;

	protected:
		void QueueJob(Job* job) noexcept override;
		void QueueJobs(Job** jobs, JPH::uint count) noexcept override;
		void FreeJob(Job* job) noexcept override;

	private:
		Raven::JobSystem& m_Jobs;
		JPH::FixedSizeFreeList<Job> m_Pool;
		// Entries submitted to m_Jobs that have not finished. A worker's decrement is its last touch of this.
		std::atomic<std::uint32_t> m_Queued{ 0 };
	};
}
