// Guards the GPU timestamp conversion behind the frame trace and upload times: a tick that was never
// written, is unavailable or is older than its begin gives no sample instead of an enormous time, the
// next pass absorbs that time, and a narrow counter may wrap.

#include "Renderer/GpuTicks.hpp"
#include "Support/Check.hpp"

#include <array>
#include <cmath>

namespace RavenTests
{
	using namespace Raven;

	constexpr double Period = 41.6667;
	constexpr GpuTickClock Clock = MakeGpuTickClock(64, Period);
	constexpr std::uint64_t Start = 1'000'000'000;
	// One millisecond at Period, to the nearest tick.
	constexpr std::uint64_t Millisecond = 24'000;

	GpuTick At(std::uint64_t milliseconds)
	{
		return { Start + milliseconds * Millisecond, 1 };
	}

	bool Near(double nanoseconds, double milliseconds)
	{
		return std::abs(nanoseconds - milliseconds * 1e6) < 10.0;
	}

	bool Near(std::optional<double> nanoseconds, double milliseconds)
	{
		return nanoseconds && Near(*nanoseconds, milliseconds);
	}

	void UnwrittenEnd()
	{
		const std::array<GpuTick, 5> ticks{ At(0), At(1), GpuTick{ 0, 1 }, At(5), At(6) };
		std::array<double, 4> passes{};
		const auto total = ReadPassTimes(Clock, ticks, passes);
		RAVEN_CHECK(Near(passes[0], 1));
		RAVEN_CHECK(std::isnan(passes[1]));
		RAVEN_CHECK(Near(passes[2], 4));
		RAVEN_CHECK(Near(passes[3], 1));
		RAVEN_CHECK(Near(total, 6));
	}

	void StaleEnd()
	{
		const std::array<GpuTick, 4> ticks{ At(2), At(3), At(1), At(5) };
		std::array<double, 3> passes{};
		const auto total = ReadPassTimes(Clock, ticks, passes);
		RAVEN_CHECK(Near(passes[0], 1));
		RAVEN_CHECK(std::isnan(passes[1]));
		RAVEN_CHECK(Near(passes[2], 2));
		RAVEN_CHECK(Near(total, 3));
	}

	void UnavailableEnd()
	{
		const std::array<GpuTick, 4> ticks{ At(0), At(1), GpuTick{ At(2).Value, 0 }, At(3) };
		std::array<double, 3> passes{};
		const auto total = ReadPassTimes(Clock, ticks, passes);
		RAVEN_CHECK(std::isnan(passes[1]));
		RAVEN_CHECK(Near(passes[2], 2));
		RAVEN_CHECK(Near(total, 3));
	}

	void InvalidFinalTick()
	{
		const std::array<GpuTick, 3> ticks{ At(0), At(1), GpuTick{ 0, 1 } };
		std::array<double, 2> passes{};
		RAVEN_CHECK(!ReadPassTimes(Clock, ticks, passes));
		RAVEN_CHECK(Near(passes[0], 1));
		RAVEN_CHECK(std::isnan(passes[1]));

		// Later than the start tick but older than the last valid one, so it ends no frame either.
		const std::array<GpuTick, 3> stale{ At(0), At(5), At(3) };
		RAVEN_CHECK(!ReadPassTimes(Clock, stale, passes));
	}

	void UnwrittenStart()
	{
		const std::array<GpuTick, 3> ticks{ GpuTick{ 0, 1 }, At(1), At(3) };
		std::array<double, 2> passes{};
		RAVEN_CHECK(!ReadPassTimes(Clock, ticks, passes));
		RAVEN_CHECK(std::isnan(passes[0]));
		RAVEN_CHECK(Near(passes[1], 2));
	}

	void NarrowCounterWrap()
	{
		constexpr GpuTickClock narrow = MakeGpuTickClock(36, Period);
		static_assert(narrow.Mask == 0xF'FFFF'FFFF);
		const GpuTick begin{ narrow.Mask - Millisecond / 2 + 1, 1 };
		const GpuTick end{ Millisecond / 2, 1 };
		RAVEN_CHECK(Near(ElapsedNanoseconds(narrow, begin, end), 1));
	}
}

int main()
{
	return RavenTests::Run("GpuTicksTests", []
	{
		RavenTests::UnwrittenEnd();
		RavenTests::StaleEnd();
		RavenTests::UnavailableEnd();
		RavenTests::InvalidFinalTick();
		RavenTests::UnwrittenStart();
		RavenTests::NarrowCounterWrap();
	});
}
