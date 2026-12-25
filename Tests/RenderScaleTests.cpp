// Guards the render scale's sizes and the controller that holds the display's refresh rate with it. The controller
// takes its time from the frames it is given, so every case is a made-up frame sequence without a clock.

#include "Renderer/RenderScale.hpp"
#include "Support/Check.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	constexpr double Target = 1.0 / 60.0;
	// The share of a frame spent waiting on the driver when the GPU or the display sets the rate.
	constexpr double GpuBound = 0.8;
	// Past the end of a window or a hold: a few frames, for the frame that crosses it and for rounding.
	constexpr double Slack = 0.1;
	constexpr double SettleSeconds = RenderScaleController::SettleFrames * Target;

	struct StepChange
	{
		double Seconds = 0.0;
		std::uint32_t Step = 0;

		friend bool operator==(const StepChange&, const StepChange&) = default;
	};

	// A controller past its first settling frames, the time given to it since, and every step it decided.
	struct Simulation
	{
		RenderScaleController Controller;
		double Seconds = 0.0;
		std::vector<StepChange> Changes;

		explicit Simulation(std::uint32_t staticStep, double target = Target)
		{
			Controller.Reset(staticStep, target);
			for (std::uint32_t frame = 0; frame < RenderScaleController::SettleFrames; ++frame)
				Controller.Add(Target, Target * GpuBound);
		}

		void AddFrame(double frameSeconds, double blockedShare = GpuBound)
		{
			Seconds += frameSeconds;
			if (const auto step = Controller.Add(frameSeconds, frameSeconds * blockedShare))
			{
				RAVEN_CHECK(*step == Controller.GetStep());
				Changes.push_back({ Seconds, *step });
			}
		}

		// Steady frames that miss this share of the target, for a length of time.
		void Play(double missed, double seconds, double blockedShare = GpuBound)
		{
			for (const double end = Seconds + seconds; Seconds < end;)
				AddFrame(Target * (1.0 + missed), blockedShare);
		}
	};

	bool IsNear(double value, double expected, double tolerance)
	{
		return value >= expected - tolerance && value <= expected + tolerance;
	}

	void Sizes()
	{
		constexpr RenderSize area{ 3840, 2160 };
		constexpr std::array<RenderSize, 7> expected{ { { 1920, 1080 }, { 2240, 1260 }, { 2560, 1440 }, { 2880, 1620 },
			{ 3200, 1800 }, { 3520, 1980 }, { 3840, 2160 } } };
		for (std::uint32_t step = MinRenderScaleStep; step <= RenderScaleSteps; ++step)
		{
			const RenderSize size = expected[step - MinRenderScaleStep];
			RAVEN_CHECK(ScaleRenderSize(area, step) == size);
			// The same scale as a fixed setting. 7/12 as a float is a little small, so rounding down loses a pixel.
			RAVEN_CHECK(ScaleRenderSize(area, static_cast<float>(step) / static_cast<float>(RenderScaleSteps)) == size);
		}
		// 796.8 x 448: rounding down would give 796.
		RAVEN_CHECK((ScaleRenderSize({ 1366, 768 }, 7u) == RenderSize{ 797, 448 }));
		// 583.9 x 409.5: both axes round up.
		RAVEN_CHECK((ScaleRenderSize({ 1001, 702 }, 7u) == RenderSize{ 584, 410 }));
		RAVEN_CHECK((ScaleRenderSize({ 1367, 769 }, RenderScaleSteps) == RenderSize{ 1367, 769 }));
		RAVEN_CHECK((ScaleRenderSize({ 1367, 769 }, 1.0f) == RenderSize{ 1367, 769 }));
		for (std::uint32_t axis = 1; axis <= 32; ++axis)
			for (std::uint32_t step = MinRenderScaleStep; step <= RenderScaleSteps; ++step)
			{
				const RenderSize size = ScaleRenderSize({ axis, 1 }, step);
				RAVEN_CHECK(size.Width >= 1 && size.Width <= axis && size.Height == 1);
			}
		// Scales no setting allows still stay inside the area.
		RAVEN_CHECK((ScaleRenderSize({ 10, 10 }, 0.01f) == RenderSize{ 1, 1 }));
		RAVEN_CHECK((ScaleRenderSize({ 10, 10 }, 2.0f) == RenderSize{ 10, 10 }));
	}

	void StaticStart()
	{
		RAVEN_CHECK(StaticRenderScaleStep({ 3840, 2160 }) == 8);
		RAVEN_CHECK(StaticRenderScaleStep({ 2560, 1440 }) == 12);
		RAVEN_CHECK(StaticRenderScaleStep({ 1280, 720 }) == 12);
		RAVEN_CHECK(StaticRenderScaleStep({ 6016, 3384 }) == 6);
		std::uint32_t previous = RenderScaleSteps;
		for (std::uint32_t unit = 40; unit <= 480; ++unit)
		{
			const std::uint32_t step = StaticRenderScaleStep({ unit * 16, unit * 9 });
			RAVEN_CHECK(step <= previous && step >= MinRenderScaleStep);
			previous = step;
		}
		RAVEN_CHECK(previous == MinRenderScaleStep);

		constexpr RenderSize area{ 3840, 2160 };
		RAVEN_CHECK(SelectRenderSize(area, 0.0f, RenderScaleSteps) == area);
		RAVEN_CHECK((SelectRenderSize(area, 0.0f, StaticRenderScaleStep(area)) == RenderSize{ 2560, 1440 }));
		RAVEN_CHECK((SelectRenderSize(area, 0.75f, RenderScaleSteps) == RenderSize{ 2880, 1620 }));
		RAVEN_CHECK((SelectRenderSize(area, 0.75f, StaticRenderScaleStep(area)) == RenderSize{ 2880, 1620 }));
	}

	void TargetIntervals()
	{
		RAVEN_CHECK(TargetFrameInterval(60.0, 0.0, 60.0) == 1.0 / 60.0);
		RAVEN_CHECK(TargetFrameInterval(60.0, 30.0, 60.0) == 1.0 / 30.0);
		RAVEN_CHECK(TargetFrameInterval(60.0, 240.0, 60.0) == 1.0 / 60.0);
		RAVEN_CHECK(TargetFrameInterval(120.0, 0.0, 60.0) == 1.0 / 60.0);
		RAVEN_CHECK(TargetFrameInterval(120.0, 0.0, 120.0) == 1.0 / 120.0);
		RAVEN_CHECK(TargetFrameInterval(0.0, 30.0, 60.0) == 0.0);
	}

	void MissedShare()
	{
		RenderScaleWindow fast;
		RenderScaleWindow oneMissed;
		RenderScaleWindow slow;
		for (int frame = 0; frame < 6; ++frame)
		{
			fast.Add(0.0084, 0.0);
			oneMissed.Add(frame == 5 ? 2.0 * Target : Target, 0.0);
			slow.Add(0.020, 0.0);
		}
		RAVEN_CHECK(fast.GetMissedShare(Target) == 0.0);
		RAVEN_CHECK(IsNear(oneMissed.GetMissedShare(Target), 1.0 / 6.0, 1e-9));
		RAVEN_CHECK(IsNear(slow.GetMissedShare(Target), 0.2, 1e-9));
	}

	void StallsAndSettling()
	{
		// Counted, the stall would make the first two seconds miss about a third.
		Simulation stalled(12);
		stalled.Play(0.0, 1.5);
		stalled.AddFrame(0.5);
		stalled.Play(0.0, 5.0);
		RAVEN_CHECK(stalled.Changes.empty());

		// The slow frames last 2.95 s, longer than the fast window.
		Simulation stepped(12);
		stepped.Play(0.17, 2.0 + Slack);
		RAVEN_CHECK(stepped.Changes.size() == 1);
		Simulation resized(12);
		resized.Controller.SettleAfterResize();
		// Start-up and loading hitch as well.
		Simulation restarted(12);
		restarted.Controller.Reset(12, Target);
		for (Simulation* simulation : { &stepped, &resized, &restarted })
		{
			const std::size_t changes = simulation->Changes.size();
			for (int frame = 0; frame < 59; ++frame)
				simulation->AddFrame(3.0 * Target);
			simulation->Play(0.0, 5.0);
			RAVEN_CHECK(simulation->Changes.size() == changes);
		}
	}

	void CpuLimited()
	{
		Simulation cpu(9);
		cpu.Play(0.30, 60.0, 0.05);
		// Nor is a clean window evidence for more pixels.
		cpu.Play(0.0, 60.0, 0.05);
		RAVEN_CHECK(cpu.Changes.empty());
		Simulation gpu(9);
		gpu.Play(0.30, 2.0 + Slack, 0.55);
		RAVEN_CHECK(gpu.Changes.size() == 1);
	}

	void FastRule()
	{
		Simulation overloaded(12);
		overloaded.Play(0.17, 2.0 + Slack);
		RAVEN_CHECK(overloaded.Changes.size() == 1 && overloaded.Changes[0].Step == 11);
		RAVEN_CHECK(!overloaded.Changes.empty() && IsNear(overloaded.Changes[0].Seconds, 2.0, 2.0 * Target));
		Simulation marginal(12);
		marginal.Play(0.05, 9.5);
		RAVEN_CHECK(marginal.Changes.empty());
	}

	void SlowRule()
	{
		Simulation marginal(12);
		marginal.Play(0.04, 10.0 + Slack);
		RAVEN_CHECK(marginal.Changes.size() == 1 && marginal.Changes[0].Step == 11);
		RAVEN_CHECK(!marginal.Changes.empty() && IsNear(marginal.Changes[0].Seconds, 10.0, 2.0 * Target));
		Simulation holding(12);
		holding.Play(0.005, 60.0);
		RAVEN_CHECK(holding.Changes.empty());
	}

	void ClimbsWhenClean()
	{
		Simulation clean(8);
		clean.Play(0.0, 180.0);
		RAVEN_CHECK(clean.Changes.size() == 4 && clean.Controller.GetStep() == RenderScaleSteps);
		for (std::size_t index = 0; index < clean.Changes.size(); ++index)
		{
			const double windows = static_cast<double>(index);
			RAVEN_CHECK(clean.Changes[index].Step == 9 + index);
			RAVEN_CHECK(IsNear(clean.Changes[index].Seconds, 10.0 + windows * (10.0 + SettleSeconds), Slack));
		}
	}

	void HoldsDouble()
	{
		// Step 9 is clean and step 10 misses 4%, for an hour.
		constexpr std::uint32_t clean = 9;
		Simulation simulation(8);
		while (simulation.Seconds < 3600.0)
			simulation.AddFrame(simulation.Controller.GetStep() > clean ? Target * 1.04 : Target);
		RAVEN_CHECK(simulation.Controller.GetStep() == clean);

		std::size_t probes = 0;
		double failed = 0.0;
		std::vector<double> waits;
		for (const StepChange& change : simulation.Changes)
		{
			RAVEN_CHECK(change.Step == clean || change.Step == clean + 1);
			if (change.Step == clean)
				failed = change.Seconds;
			else if (++probes > 1)
				waits.push_back(change.Seconds - failed);
		}
		RAVEN_CHECK(probes <= 7);
		// A probe starts at the end of the first clean window after the hold.
		constexpr std::array<double, 6> holds{ 60.0, 120.0, 240.0, 480.0, 960.0, 960.0 };
		RAVEN_CHECK(waits.size() == holds.size());
		for (std::size_t index = 0; index < waits.size() && index < holds.size(); ++index)
			RAVEN_CHECK(waits[index] >= holds[index] - 1e-6 &&
				waits[index] <= holds[index] + RenderScaleController::SlowWindowSeconds + Slack);
	}

	void ForcedDownHolds()
	{
		// Clean long enough to show that step 12 was held, not on trial.
		Simulation simulation(12);
		simulation.Play(0.0, 30.0);
		while (simulation.Changes.empty() && simulation.Seconds < 40.0)
			simulation.AddFrame(Target * 1.17);
		RAVEN_CHECK(simulation.Changes.size() == 1 && simulation.Controller.GetStep() == 11);
		const double forced = simulation.Changes.empty() ? 0.0 : simulation.Changes[0].Seconds;
		simulation.Play(0.0, forced + 60.0 - simulation.Seconds - Slack);
		RAVEN_CHECK(simulation.Changes.size() == 1);
		simulation.Play(0.0, 10.0 + 2.0 * Slack);
		RAVEN_CHECK(simulation.Changes.size() == 2 && simulation.Controller.GetStep() == 12);
	}

	void ProbeCause()
	{
		Simulation simulation(8);
		RAVEN_CHECK(!simulation.Controller.GetLastChange());
		simulation.Play(0.0, 10.0 + Slack);
		const auto change = simulation.Controller.GetLastChange();
		RAVEN_CHECK(change && change->Step == 9 && change->Cause == RenderScaleCause::Probe);
		// Rounding in the window's sum leaves far less than this.
		RAVEN_CHECK(change && IsNear(change->MissedShare, 0.0, 1e-9) && change->HoldSeconds == 0.0);
		simulation.Controller.Reset(8, Target);
		RAVEN_CHECK(!simulation.Controller.GetLastChange());
	}

	void ProbeFailedCause()
	{
		// Step 9 is clean and step 10 misses 4%.
		constexpr std::uint32_t clean = 9;
		Simulation simulation(clean);
		std::vector<double> holds;
		while (holds.size() < 3 && simulation.Seconds < 600.0)
		{
			const std::size_t changes = simulation.Changes.size();
			simulation.AddFrame(simulation.Controller.GetStep() > clean ? Target * 1.04 : Target);
			if (simulation.Changes.size() == changes || simulation.Controller.GetStep() != clean)
				continue;
			const auto change = simulation.Controller.GetLastChange();
			RAVEN_CHECK(change && change->Step == clean && change->Cause == RenderScaleCause::ProbeFailed);
			RAVEN_CHECK(change && IsNear(change->MissedShare, 0.04, 0.005));
			holds.push_back(change ? change->HoldSeconds : 0.0);
		}
		RAVEN_CHECK((holds == std::vector<double>{ 60.0, 120.0, 240.0 }));
	}

	void MissedCause()
	{
		Simulation simulation(12);
		simulation.Play(0.17, 2.0 + Slack);
		const auto change = simulation.Controller.GetLastChange();
		RAVEN_CHECK(change && change->Step == 11 && change->Cause == RenderScaleCause::Missed);
		RAVEN_CHECK(change && IsNear(change->MissedShare, 0.17, 0.005) && change->HoldSeconds == 60.0);
	}

	void Floor()
	{
		Simulation simulation(MinRenderScaleStep);
		RAVEN_CHECK(!simulation.Controller.TakeFloorReport());
		simulation.Play(0.50, 30.0);
		RAVEN_CHECK(simulation.Changes.empty() && simulation.Controller.GetStep() == MinRenderScaleStep);
		RAVEN_CHECK(simulation.Controller.TakeFloorReport());
		RAVEN_CHECK(!simulation.Controller.TakeFloorReport());
		simulation.Play(0.50, 30.0);
		RAVEN_CHECK(!simulation.Controller.TakeFloorReport());
	}

	void ResetForgets()
	{
		Simulation simulation(9);
		simulation.Play(0.17, 2.0 + Slack);
		RAVEN_CHECK(simulation.Controller.GetStep() == 8);
		simulation.Controller.Reset(10, Target);
		RAVEN_CHECK(simulation.Controller.GetStep() == 10);
		// Without the reset's clearing, step 9 would still be held.
		simulation.Controller.Reset(8, Target);
		simulation.Play(0.0, SettleSeconds + 10.0 + Slack);
		RAVEN_CHECK(simulation.Controller.GetStep() == 9);
	}

	void NoTarget()
	{
		Simulation simulation(8, 0.0);
		simulation.Play(0.50, 60.0);
		simulation.Play(0.0, 60.0);
		RAVEN_CHECK(simulation.Changes.empty() && simulation.Controller.GetStep() == 8);
		RAVEN_CHECK(!simulation.Controller.TakeFloorReport());
	}

	void Repeatable()
	{
		const auto play = []
		{
			Simulation simulation(8);
			std::uint32_t random = 1;
			for (int section = 0; section < 200; ++section)
			{
				random = random * 1664525u + 1013904223u;
				simulation.Play((random >> 24) / 1024.0 - 0.1, 3.0);
				simulation.Play(0.0, (random >> 16) % 32);
			}
			return simulation.Changes;
		};
		const std::vector<StepChange> first = play();
		RAVEN_CHECK(first.size() > 2);
		RAVEN_CHECK(first == play());
	}
}

int main()
{
	return RavenTests::Run("RenderScaleTests", []
	{
		RavenTests::Sizes();
		RavenTests::StaticStart();
		RavenTests::TargetIntervals();
		RavenTests::MissedShare();
		RavenTests::StallsAndSettling();
		RavenTests::CpuLimited();
		RavenTests::FastRule();
		RavenTests::SlowRule();
		RavenTests::ClimbsWhenClean();
		RavenTests::HoldsDouble();
		RavenTests::ForcedDownHolds();
		RavenTests::ProbeCause();
		RavenTests::ProbeFailedCause();
		RavenTests::MissedCause();
		RavenTests::Floor();
		RavenTests::ResetForgets();
		RavenTests::NoTarget();
		RavenTests::Repeatable();
	});
}
