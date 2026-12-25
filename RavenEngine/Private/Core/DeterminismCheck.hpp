#pragma once

#include "Raven/Platform/Input.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace Raven
{
	class Scene;
	class SceneCommands;
	struct SceneFile;
	namespace ECS
	{
		class Registry;
	}

	// The determinism check (docs/GameServicesDesign.md, FD-48): a scripted key lane drives the real
	// frame loop one fixed tick per frame; the scene is hashed after every tick, restarted with the
	// same seed, played again and compared.
	class DeterminismCheck
	{
	public:
		explicit DeterminismCheck(std::uint32_t ticks) : m_Ticks(ticks) {}

		bool IsActive() const noexcept { return m_Ticks != 0; }
		bool IsFinished() const noexcept { return m_Pass == Pass::Done; }

		// The scripted input of the next frame: steering, jumps and camera turns as key holds. It follows
		// the ticks played in this run, not frames, so loading frames never shift it; nothing is held
		// before a run's first tick.
		const InputState& NextInput();

		// After the frame's Update, before its commands apply: in the first run only, one cosmetic
		// spawn, as game code makes in Update. Its ID comes from the presentation sequence, so the
		// second run's simulation IDs still match, and the hash leaves it out (AA2-GP-03 step 5).
		void FramePhase(SceneCommands& commands);

		// After each fixed step: records or compares the scene's hash.
		void AfterStep(const Scene& scene, const ECS::Registry& registry);

		// True once, when the second run should start from the scene file again.
		bool TakeRestart() noexcept { return std::exchange(m_Restart, false); }
		void OnRestart() noexcept { m_TicksThisRun = 0; }

		// After the loop: throws unless both runs matched at every tick.
		void Report() const;

	private:
		// The simulation alone: entities created in Control or Update are presentation, and so is the camera looked
		// through, which many games fly once a frame. A simulation that reads it still shows in everything it moves.
		static SceneFile WithoutPresentation(SceneFile file, const Scene& scene, const ECS::Registry& registry);

		enum class Pass : std::uint8_t { Record, Compare, Done };
		std::uint32_t m_Ticks = 0;
		bool m_Spawned = false;
		Pass m_Pass = Pass::Record;
		std::vector<std::uint64_t> m_Hashes;
		// The first run's first ticks, as many as fit in memory: a battle's scene is megabytes a tick.
		std::vector<std::vector<std::byte>> m_Snapshots;
		std::size_t m_SnapshotBytes = 0;
		std::size_t m_Compared = 0;
		std::optional<std::size_t> m_Diverged;
		bool m_Restart = false;
		std::uint64_t m_TicksThisRun = 0;
		InputState m_Input;
	};
}
