#pragma once

#include <functional>
#include <utility>
#include <vector>

namespace Raven
{
	// Pipelines built for a shader reload, waiting to replace the ones in use (docs/HotReloadDesign.md,
	// H2 and H7). Building may throw; a commit only retires the old pipelines (R3) and moves the new
	// ones in. A reload group builds every candidate first and then commits all of them, so a failure
	// part-way through leaves the whole group on its last good version.
	class VulkanPipelineSwaps
	{
	public:
		// `commit` must not throw: it runs once the whole group has built.
		void Add(std::function<void()> commit) { m_Commits.push_back(std::move(commit)); }
		void Commit()
		{
			for (auto& commit : m_Commits)
				commit();
			m_Commits.clear();
		}
		// Builds and swaps at once, for an owner's first pipelines: `prepare(swaps)` adds the swaps.
		template<typename Prepare>
		static void Apply(Prepare&& prepare)
		{
			VulkanPipelineSwaps swaps;
			prepare(swaps);
			swaps.Commit();
		}

	private:
		std::vector<std::function<void()>> m_Commits;
	};
}
