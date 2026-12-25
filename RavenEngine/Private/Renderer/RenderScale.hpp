#pragma once

#include "Raven/Renderer/RendererConfig.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// The scene's render size as a share of the area it is shown in, and the controller that picks that share from
// missed display refreshes. Pure logic without a clock or a device, so tests drive it with made-up frames.
namespace Raven
{
	// The automatic scale moves in twelfths: neighbours differ by 16% to 27% in pixels, enough for a step to matter,
	// and common display sizes divide evenly.
	inline constexpr std::uint32_t RenderScaleSteps = 12;
	// Half the area on each axis, the smallest scale the graphics settings accept: below it the upscale is too soft.
	inline constexpr std::uint32_t MinRenderScaleStep = 6;
	static_assert(MinRenderScaleStep ==
		static_cast<std::uint32_t>(GraphicsSettings::MinRenderScale * static_cast<float>(RenderScaleSteps)),
		"The lowest step and GraphicsSettings::MinRenderScale state one limit");
	// The check above rounds down, so a limit between two steps needs this one too.
	static_assert(static_cast<float>(MinRenderScaleStep) >=
		GraphicsSettings::MinRenderScale * static_cast<float>(RenderScaleSteps),
		"The lowest step renders less than GraphicsSettings::MinRenderScale allows");
	// The size the quality tiers' frame rate targets are stated for (GraphicsQuality).
	inline constexpr std::uint64_t AutomaticPixelBudget = 2560 * 1440;

	struct RenderSize
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;

		friend bool operator==(const RenderSize&, const RenderSize&) = default;
	};

	// The size at step twelfths of area, rounded to nearest; the full step returns area unchanged.
	constexpr RenderSize ScaleRenderSize(RenderSize area, std::uint32_t step) noexcept
	{
		const auto scaleAxis = [step](std::uint32_t axis)
		{
			const std::uint32_t scaled = (axis * step + RenderScaleSteps / 2) / RenderScaleSteps;
			return std::min(std::max(scaled, 1u), axis);
		};
		return { scaleAxis(area.Width), scaleAxis(area.Height) };
	}

	// The size at a fixed scale setting, rounded to nearest.
	constexpr RenderSize ScaleRenderSize(RenderSize area, float scale) noexcept
	{
		const auto scaleAxis = [scale](std::uint32_t axis)
		{
			const auto scaled = static_cast<std::uint32_t>(static_cast<double>(axis) * static_cast<double>(scale) + 0.5);
			return std::min(std::max(scaled, 1u), axis);
		};
		return { scaleAxis(area.Width), scaleAxis(area.Height) };
	}

	// Where the automatic scale starts: the largest step whose pixels fit the budget, or the smallest step.
	constexpr std::uint32_t StaticRenderScaleStep(RenderSize area) noexcept
	{
		for (std::uint32_t step = RenderScaleSteps; step > MinRenderScaleStep; --step)
		{
			const RenderSize size = ScaleRenderSize(area, step);
			if (static_cast<std::uint64_t>(size.Width) * size.Height <= AutomaticPixelBudget)
				return step;
		}
		return MinRenderScaleStep;
	}

	// The render size for the setting. A setting of 0 means automatic, which renders at automaticStep.
	constexpr RenderSize SelectRenderSize(RenderSize area, float setting, std::uint32_t automaticStep) noexcept
	{
		return setting > 0.0f ? ScaleRenderSize(area, setting) : ScaleRenderSize(area, automaticStep);
	}

	// The frame interval in seconds the automatic scale holds: the longest of the display's, the frame rate cap's
	// (capFps 0 for none) and the quality tier's. 0, no target, when the refresh rate is unknown.
	constexpr double TargetFrameInterval(double refreshHz, double capFps, double tierFps) noexcept
	{
		if (refreshHz <= 0.0)
			return 0.0;
		const double interval = std::max(1.0 / refreshHz, 1.0 / tierFps);
		return capFps > 0.0 ? std::max(interval, 1.0 / capFps) : interval;
	}

	// Frame times summed until a RenderScaleController rule judges them.
	struct RenderScaleWindow
	{
		// Waiting for less of the window than this means the CPU sets the frame rate, which fewer pixels do not help.
		static constexpr double MinBlockedShare = 0.5;

		double Seconds = 0.0;
		double BlockedSeconds = 0.0;
		std::uint32_t Frames = 0;

		constexpr void Add(double frameSeconds, double blockedSeconds) noexcept
		{
			Seconds += frameSeconds;
			BlockedSeconds += blockedSeconds;
			++Frames;
		}

		constexpr bool IsCpuLimited() const noexcept { return BlockedSeconds < Seconds * MinBlockedShare; }

		// How much longer than the target the frames took on average. A mean, so it does not matter how a driver
		// spreads its waits; frames shorter than the target only lower it, because a display may be paced faster
		// than the rate it reports.
		constexpr double GetMissedShare(double targetInterval) const noexcept
		{
			return Frames == 0 ? 0.0 : std::max(Seconds / (Frames * targetInterval) - 1.0, 0.0);
		}
	};

	// Why the controller changed the step.
	enum class RenderScaleCause : std::uint8_t
	{
		// Refreshes were missed at a step that was not being tried.
		Missed,
		// The step above is being tried.
		Probe,
		// The step being tried missed refreshes.
		ProbeFailed,
	};

	struct RenderScaleChange
	{
		// The step changed to.
		std::uint32_t Step = 0;
		RenderScaleCause Cause = RenderScaleCause::Missed;
		// The missed share of the window that decided the change, as a fraction.
		double MissedShare = 0.0;
		// How long the step that was left is held back; 0 for a probe, which leaves none behind.
		double HoldSeconds = 0.0;
	};

	// Holds a target frame interval by moving the render scale one step at a time. It steps down when refreshes are
	// missed. It steps up only to try: a step that fails is held back for a time that doubles with each failure, so
	// the scale settles instead of oscillating. GPU time is not an input, because a GPU that lowers its clock when it
	// has slack shows no headroom in it. All time is the sum of the frames it is given.
	class RenderScaleController
	{
	public:
		// A frame longer than this many targets is a load or a window drag, not the cost of the scene.
		static constexpr double LongFrameTargets = 4.0;
		// One second at 60 Hz covers a resize's own hitch and the GPU's change of performance state after it.
		static constexpr std::uint32_t SettleFrames = 60;
		// Clear overload is answered fast: the showcase scenes at 3840 x 2160 miss 17% to 48%.
		static constexpr double FastWindowSeconds = 2.0;
		static constexpr double FastMissedShare = 0.10;
		// A marginal step needs a longer look: measured ones miss 4.0%, while steps that hold miss at most 0.5%.
		static constexpr double SlowWindowSeconds = 10.0;
		static constexpr double SlowMissedShare = 0.01;
		// Long enough that a failed try, about 11 seconds, is a small part of the time until the next one.
		static constexpr double FirstHoldSeconds = 60.0;
		// Still tries again now and then, because a scene can become cheaper; keeps a failing step to seven tries an hour.
		static constexpr double MaxHoldSeconds = 16.0 * 60.0;

		// Starts again at staticStep and forgets every hold. A targetInterval of 0 switches the controller off.
		void Reset(std::uint32_t staticStep, double targetInterval) noexcept
		{
			*this = {};
			m_Step = staticStep;
			m_TargetInterval = targetInterval;
			SettleAfterResize();
		}

		// Takes one frame's interval and the part of it spent in driver calls that can block. Returns the new step
		// when it decides one; the caller resizes to it.
		std::optional<std::uint32_t> Add(double frameSeconds, double blockedSeconds) noexcept
		{
			if (m_TargetInterval <= 0.0)
				return std::nullopt;
			// Holds run on through the frames left out below.
			m_ElapsedSeconds += frameSeconds;
			if (m_SettleFrames > 0)
			{
				--m_SettleFrames;
				return std::nullopt;
			}
			if (frameSeconds > LongFrameTargets * m_TargetInterval)
				return std::nullopt;

			m_Fast.Add(frameSeconds, blockedSeconds);
			m_Slow.Add(frameSeconds, blockedSeconds);
			if (m_Fast.Seconds >= FastWindowSeconds)
			{
				const RenderScaleWindow window = m_Fast;
				m_Fast = {};
				const double missed = window.GetMissedShare(m_TargetInterval);
				if (!window.IsCpuLimited() && missed >= FastMissedShare)
					return StepDown(missed);
			}
			if (m_Slow.Seconds < SlowWindowSeconds)
				return std::nullopt;
			const RenderScaleWindow window = m_Slow;
			m_Slow = {};
			if (window.IsCpuLimited())
				return std::nullopt;
			const double missed = window.GetMissedShare(m_TargetInterval);
			return missed > SlowMissedShare ? StepDown(missed) : StepUp(missed);
		}

		std::uint32_t GetStep() const noexcept { return m_Step; }
		// In seconds; 0 while the controller is off.
		double GetTargetInterval() const noexcept { return m_TargetInterval; }
		// The latest step Add returned and why; none since a Reset.
		std::optional<RenderScaleChange> GetLastChange() const noexcept { return m_LastChange; }

		// Leaves the next frames out and starts the windows again. Steps and Reset do this themselves; the caller
		// does it after a resize that had another cause.
		void SettleAfterResize() noexcept
		{
			m_SettleFrames = SettleFrames;
			m_Fast = {};
			m_Slow = {};
		}

		// True once after a Reset, when the smallest step still misses refreshes: the caller logs that a lower
		// quality tier is what helps now.
		bool TakeFloorReport() noexcept
		{
			const bool report = m_FloorReport == FloorReport::Pending;
			if (report)
				m_FloorReport = FloorReport::Taken;
			return report;
		}

	private:
		enum class FloorReport : std::uint8_t
		{
			None, Pending, Taken,
		};

		// What is known of a step that failed.
		struct StepHold
		{
			double UntilSeconds = 0.0;
			std::uint32_t Failures = 0;
		};

		// Leaves a step that failed, whether it was being tried or had held before, and holds it back.
		std::optional<std::uint32_t> StepDown(double missedShare) noexcept
		{
			if (m_Step <= MinRenderScaleStep)
			{
				if (m_FloorReport == FloorReport::None)
					m_FloorReport = FloorReport::Pending;
				return std::nullopt;
			}
			StepHold& hold = m_Holds[m_Step];
			const double seconds = std::min(FirstHoldSeconds * static_cast<double>(1u << hold.Failures), MaxHoldSeconds);
			hold.UntilSeconds = m_ElapsedSeconds + seconds;
			// Counting stops at the longest hold, which keeps the shift above in range.
			if (seconds < MaxHoldSeconds)
				++hold.Failures;
			--m_Step;
			m_LastChange = { m_Step, m_Probing ? RenderScaleCause::ProbeFailed : RenderScaleCause::Missed, missedShare, seconds };
			m_Probing = false;
			SettleAfterResize();
			return m_Step;
		}

		// After a clean slow window: the current step has passed, and the one above is tried unless it is held.
		std::optional<std::uint32_t> StepUp(double missedShare) noexcept
		{
			m_Probing = false;
			m_Holds[m_Step].Failures = 0;
			if (m_Step >= RenderScaleSteps || m_ElapsedSeconds < m_Holds[m_Step + 1].UntilSeconds)
				return std::nullopt;
			++m_Step;
			m_LastChange = { m_Step, RenderScaleCause::Probe, missedShare, 0.0 };
			m_Probing = true;
			SettleAfterResize();
			return m_Step;
		}

		std::uint32_t m_Step = RenderScaleSteps;
		double m_TargetInterval = 0.0;
		double m_ElapsedSeconds = 0.0;
		std::uint32_t m_SettleFrames = 0;
		// The current step was stepped up to and has not passed a slow window yet.
		bool m_Probing = false;
		std::optional<RenderScaleChange> m_LastChange;
		RenderScaleWindow m_Fast;
		RenderScaleWindow m_Slow;
		// Indexed by step. A held step is a ceiling, since steps are climbed one at a time.
		std::array<StepHold, RenderScaleSteps + 1> m_Holds{};
		FloorReport m_FloorReport = FloorReport::None;
	};
}
