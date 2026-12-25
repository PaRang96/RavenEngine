#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace Raven
{
	// Turns GPU timestamp ticks into times and refuses ticks that were never written. It exists for two
	// observed inputs: an end tick of 0 on KosmicKrisp, and an unavailable result on MoltenVK. Plain
	// subtraction turns either one into an enormous time.

	// One query as VK_QUERY_RESULT_64_BIT with VK_QUERY_RESULT_WITH_AVAILABILITY_BIT returns it.
	struct GpuTick
	{
		std::uint64_t Value = 0;
		std::uint64_t Available = 0;
	};
	static_assert(sizeof(GpuTick) == 16);

	// The counter's valid bits as a mask, and the nanoseconds one tick lasts.
	struct GpuTickClock
	{
		std::uint64_t Mask = 0;
		double Period = 0.0;
	};

	// Returns the clock of a counter with this many valid bits and this many nanoseconds per tick.
	constexpr GpuTickClock MakeGpuTickClock(std::uint32_t validBits, double period) noexcept
	{
		const auto mask = validBits >= 64 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{ 1 } << validBits) - 1;
		return { mask, period };
	}

	// Returns whether the GPU wrote this tick: the result is available and is not 0.
	inline bool IsWritten(GpuTick tick) noexcept
	{
		return tick.Available != 0 && tick.Value != 0;
	}

	// Returns the time from begin to end, or no value if either was never written or end lies before begin.
	inline std::optional<double> ElapsedNanoseconds(const GpuTickClock& tickClock, GpuTick begin, GpuTick end) noexcept
	{
		if (!IsWritten(begin) || !IsWritten(end))
			return std::nullopt;
		// A narrow counter may wrap between the two ticks, so "before" is a difference in the upper half
		// of its range rather than a smaller value.
		const auto difference = (end.Value - begin.Value) & tickClock.Mask;
		if (difference > tickClock.Mask / 2)
			return std::nullopt;
		return static_cast<double>(difference) * tickClock.Period;
	}

	// Fills passes (quiet NaN = no sample) from a start tick and one end tick per pass, and returns the
	// time from first to last tick, or no value unless both are valid. The last tick is also invalid when
	// it is older than the last valid tick before it.
	inline std::optional<double> ReadPassTimes(const GpuTickClock& tickClock, std::span<const GpuTick> ticks,
		std::span<double> passes) noexcept
	{
		GpuTick previous = ticks.front();
		bool isLastRefused = false;
		for (std::size_t pass = 0; pass < passes.size(); ++pass)
		{
			const GpuTick end = ticks[pass + 1];
			const auto elapsed = ElapsedNanoseconds(tickClock, previous, end);
			isLastRefused = !elapsed;
			passes[pass] = elapsed.value_or(std::numeric_limits<double>::quiet_NaN());
			// A refused tick is skipped so the next pass absorbs its time. Without any earlier written
			// tick there is nothing to keep, so measuring starts here.
			if (elapsed || !IsWritten(previous))
				previous = end;
		}
		if (isLastRefused)
			return std::nullopt;
		return ElapsedNanoseconds(tickClock, ticks.front(), ticks.back());
	}
}
