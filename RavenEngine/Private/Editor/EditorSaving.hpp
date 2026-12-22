#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	class JobSystem;

	// The editor's recovery copies (docs/EditorDesign.md, section 3.7): one folder per scene under the user's own Raven
	// folder, never in game content. Each copy is named by its UTC time in milliseconds, so names sort by age and a copy
	// moved or touched keeps its time.
	class RecoveryStore
	{
	public:
		using Clock = std::chrono::system_clock;
		struct Copy
		{
			std::filesystem::path Path;
			Clock::time_point Time;
		};

		// Empty: no copies are kept.
		explicit RecoveryStore(std::filesystem::path root = {}) : m_Root(std::move(root)) {}
		bool IsEnabled() const noexcept { return !m_Root.empty(); }
		const std::filesystem::path& GetRoot() const noexcept { return m_Root; }

		// Writes bytes as the scene's copy taken at `time`, then removes its oldest copies beyond `keep` (at least one
		// stays). The copy at `offered`, which the user has not answered yet, stays and is not counted. Throws when the
		// write fails.
		RAVEN_API std::filesystem::path Write(AssetId scene, std::span<const std::byte> bytes, Clock::time_point time,
			std::uint32_t keep, const std::filesystem::path& offered = {});
		// The scene's copies, oldest first.
		RAVEN_API std::vector<Copy> List(AssetId scene) const;
		RAVEN_API std::optional<Copy> FindNewest(AssetId scene) const;
		// Every copy of the scene, after a successful save. Returns how many were removed.
		RAVEN_API std::size_t Remove(AssetId scene);
		// Copies of any scene taken before `cutoff` (the age limit, at start). Returns how many were removed.
		RAVEN_API std::size_t RemoveOlderThan(Clock::time_point cutoff);

	private:
		std::filesystem::path GetFolder(AssetId scene) const;
		std::filesystem::path m_Root;
	};

	// Encodes a captured scene and writes it on a background job, one at a time (docs/EditorDesign.md, T6): the frame
	// holds only for the capture. Without workers the job runs on the calling thread.
	class SceneWriter
	{
	public:
		using Write = std::function<void(std::span<const std::byte>)>;
		struct Result
		{
			// Empty when it succeeded.
			std::string Error;
			std::size_t Bytes = 0;
			// Encode and write, on the job.
			double Milliseconds = 0.0;
		};

		explicit SceneWriter(JobSystem* workers = nullptr) noexcept : m_Workers(workers) {}
		// Waits for a write in progress.
		RAVEN_API ~SceneWriter();
		SceneWriter(const SceneWriter&) = delete;
		SceneWriter& operator=(const SceneWriter&) = delete;

		void SetWorkers(JobSystem* workers) noexcept { m_Workers = workers; }
		// A write was started and its result not yet taken.
		bool IsBusy() const noexcept { return m_Started; }
		// Starts encoding `file` and passing its bytes to `write`, which may throw. Throws std::logic_error while busy.
		RAVEN_API void Start(SceneFile file, Write write);
		// The finished write's result, once; empty while it runs or when none was started.
		RAVEN_API std::optional<Result> Take();
		// Waits for the write in progress and returns its result (empty when none was started).
		RAVEN_API std::optional<Result> Finish();

	private:
		static void Run(void* context, std::uint32_t) noexcept;

		JobSystem* m_Workers;
		SceneFile m_File;
		Write m_Write;
		Result m_Result;
		bool m_Started = false;
		std::atomic<bool> m_Done{ false };
	};
}
