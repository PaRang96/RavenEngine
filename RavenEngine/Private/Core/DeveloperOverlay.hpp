#pragma once

#include "Core/FrameTrace.hpp"
#include "Raven/Renderer/RenderView.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	namespace UI
	{
		class Ui;
	}

	// The engine's developer overlay, drawn by the developer UI context over the game's (docs/UIDesign.md): the UI
	// preview's state, recent problems, the overdraw view's scale and the GPU timing panel.

	// The UI preview mode (docs/UIDesign.md, layer 1): one registered entry alone, without playing,
	// with the switches that expose layout problems early.
	struct UiPreview
	{
		static constexpr float Scales[] = { 1.0f, 1.5f, 2.0f, 0.75f };
		// -1 while the game plays.
		int Entry = -1;
		std::size_t Scale = 0;
		bool RightToLeft = false;
		bool Pseudo = false;
	};

	// On-screen diagnostics at the bottom left: warnings and errors of the last ten seconds, such as failed reloads,
	// the preview's state, and the overdraw view's scale while that view is on.
	void DrawDeveloperOverlay(UI::Ui& ui, const UiPreview& preview, const std::vector<std::string>& entries,
		bool showProblems, RenderView view);

	// The GPU time of each render pass on screen (docs/VisualQualityDesign.md, V10, T14), shown and hidden by Ctrl+F7 in
	// development hosts. Over the last second of timed frames it lists each pass's typical time (the median) and its
	// time on slow frames (the 95th percentile), refreshed twice a second so the numbers stay readable. A pass
	// the driver gave no time for in that second shows a dash. While shown, every frame is timed, as in a frame trace.
	// Above the passes it names the size the scene renders at, once a frame has reported one.
	class GpuTimingPanel
	{
	public:
		bool IsShown() const noexcept { return m_Shown; }
		void Toggle();
		// A finished frame's metrics and the passes its GPU times follow. The latest nonzero render size is kept from
		// every frame. Frames without GPU times add nothing to the history; other pass names (after a settings change or
		// a resize) start the history again.
		void Add(const FrameMetrics& metrics, std::span<const std::string> passes);
		void Draw(UI::Ui& ui) const;

	private:
		using Clock = std::chrono::steady_clock;
		// Each pass's time in nanoseconds, NaN for none, then the whole frame's.
		using Times = std::array<double, MaxTimedPasses + 1>;
		struct Sample
		{
			Clock::time_point Time;
			Times Passes{};
		};
		struct Row
		{
			std::string Name;
			double Typical = 0.0;
			double Slow = 0.0;
			// No sample had a time, so the row shows a dash for both numbers.
			bool Empty = false;
		};

		void Refresh();

		bool m_Shown = false;
		std::vector<std::string> m_Passes;
		std::vector<Sample> m_Samples;
		std::vector<Row> m_Rows;
		Clock::time_point m_Refreshed{};
		std::uint32_t m_RenderWidth = 0;
		std::uint32_t m_RenderHeight = 0;
		// The render size as drawn, formatted only when it changes; empty while no frame has reported one.
		std::string m_SceneLine;
	};
}
