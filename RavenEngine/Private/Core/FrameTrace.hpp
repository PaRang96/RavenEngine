#pragma once

#include "Raven/Core/Api.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <span>

namespace Raven
{
	using TraceClock = std::chrono::steady_clock;

	inline std::int64_t TraceNanoseconds(TraceClock::duration duration)
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
	}

	// Render-graph passes the frame trace has a column for: headroom for V7 and V8's passes, at 256 bytes per
	// sample. The frame renderer rejects a graph with more (docs/CodingRules.md, rule 11).
	inline constexpr std::size_t MaxTimedPasses = 32;

	struct FrameMetrics
	{
		std::int64_t Start = 0;
		std::int64_t Gameplay = 0;
		std::int64_t SceneGather = 0;
		std::int64_t WorldTransforms = 0;
		// Sampling the characters' poses and their skins (docs/SkeletalAnimationDesign.md, T14).
		std::int64_t Animation = 0;
		// Moving the characters' clips and graphs by the frame's fixed steps, with the colliders on their joints
		// (docs/CharactersDesign.md, CH6); part of Gameplay.
		std::int64_t AnimationStep = 0;
		// Time the shared workers spent running frame jobs during the frame, added up over every worker
		// (docs/CrowdsDesign.md, section 19).
		std::int64_t Jobs = 0;
		std::int64_t RenderPrepare = 0;
		std::int64_t RecordSubmit = 0;
		std::int64_t FenceWait = 0;
		std::int64_t AcquireWait = 0;
		std::int64_t PresentWait = 0;
		std::int64_t Presented = 0;
		// Start of the earlier frame the GPU times below belong to, since a later frame delivers them; 0 means no
		// result this frame, and the times then mean nothing.
		std::int64_t GpuFrame = 0;
		// GPU time from that frame's first timestamp to its last.
		double Gpu = std::numeric_limits<double>::quiet_NaN();
		// GPU time of the scene upload and culling passes (Prepare, and Occlusion where the frame culls by occlusion); NaN
		// as in GpuPasses.
		double GpuCull = std::numeric_limits<double>::quiet_NaN();
		// GPU time of each render-graph pass in order (docs/VisualQualityDesign.md, T2); the renderer logs the pass
		// names once. A pass the driver gave no time for is NaN, and the next timed pass includes its time.
		std::array<double, MaxTimedPasses> GpuPasses = []
		{
			std::array<double, MaxTimedPasses> passes{};
			passes.fill(std::numeric_limits<double>::quiet_NaN());
			return passes;
		}();
		std::size_t VisibleMeshes = 0;
		std::size_t DrawCalls = 0;
		std::uint64_t GameGeneration = 0;
		double DeltaSeconds = 0;
		double BenchmarkPhase = std::numeric_limits<double>::quiet_NaN();
		bool SceneReplaced = false;
		// Physics steps of the frame (docs/GameServicesDesign.md, FD-32): sync, simulation and
		// write-back, then the world's state after the latest step.
		std::int64_t Physics = 0;
		std::uint32_t PhysicsBodies = 0;
		std::uint32_t PhysicsActive = 0;
		std::uint32_t PhysicsContacts = 0;
		// UI layout and draw-list build after Update: every context's EndFrame, text included, and the
		// glyph uploads gathered for the frame (docs/UIDesign.md, section 7; measurement 7).
		std::int64_t Ui = 0;
		std::uint32_t UiQuads = 0;
		// The editor's UI context alone: its declaration and its EndFrame (docs/EditorDesign.md, budget 1).
		std::int64_t EditorUi = 0;
		// Sprites in the render world this frame, opaque, cut-out and blended (docs/RenderingContentDesign.md, B1, B5).
		std::uint32_t Sprites = 0;
		// GPU time of the upload batches that completed since the previous frame, and the bytes of device
		// memory allocated (docs/RenderingContentDesign.md, measurement 6).
		std::int64_t UploadGpu = 0;
		std::uint64_t GpuMemory = 0;
		// The part of RecordSubmit that writes the frame's uniform, object records and instances into the mapped ring
		// (CQ2-RFRAME-04): the copy the CPU makes each frame for the GPU.
		std::int64_t RecordUpload = 0;
		// The size the scene's images had in this frame, the drawable's size at render scale 1; 0 until a renderer
		// reports it.
		std::uint32_t RenderWidth = 0;
		std::uint32_t RenderHeight = 0;
	};

	// The metrics of the frame in progress on this thread, or null when the frame is not timed.
	RAVEN_API FrameMetrics* GetFrameMetrics() noexcept;

	// Times one frame on this thread while it lives, when capture is true: GetFrameMetrics returns its metrics.
	class ActiveFrameMetrics
	{
	public:
		ActiveFrameMetrics(bool capture, TraceClock::time_point start);
		~ActiveFrameMetrics();
		ActiveFrameMetrics(const ActiveFrameMetrics&) = delete;
		ActiveFrameMetrics& operator=(const ActiveFrameMetrics&) = delete;

		std::optional<FrameMetrics> Metrics;
	};

	// One traced frame: its metrics, the host's whole work time and whether the window could draw.
	struct FrameSample
	{
		FrameMetrics Metrics;
		std::int64_t Work = 0;
		bool Drawable = false;
	};

	struct GameSystemStats;

	// The frame trace (RAVEN_FRAME_TRACE) and the records written beside it after the run; each throws when the file
	// cannot be written. The frame trace has one column per FrameMetrics field and per pass slot
	// (docs/VisualQualityDesign.md, T2).
	void WriteFrameTrace(const std::filesystem::path& path, std::span<const FrameSample> samples);
	// Per-system host time, accumulated across reloads.
	void WriteSystemTrace(const std::filesystem::path& path, std::span<const GameSystemStats> systems);
	// Every watched input's dependency record (docs/HotReloadDesign.md, H1 and H7).
	void WriteReloadTrace(const std::filesystem::path& path);

	class FrameSection
	{
	public:
		explicit FrameSection(std::int64_t* total) noexcept : m_Total(total)
		{
			if (m_Total)
				m_Start = TraceClock::now();
		}

		~FrameSection() { End(); }
		FrameSection(const FrameSection&) = delete;
		FrameSection& operator=(const FrameSection&) = delete;

		void End() noexcept
		{
			if (m_Total)
			{
				*m_Total += TraceNanoseconds(TraceClock::now() - m_Start);
				m_Total = nullptr;
			}
		}

	private:
		std::int64_t* m_Total;
		TraceClock::time_point m_Start;
	};
}
