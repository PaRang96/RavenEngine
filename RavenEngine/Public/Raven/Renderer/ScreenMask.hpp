#pragma once

#include <cstdint>
#include <span>

namespace Raven
{
	// The largest grid a screen mask may have along each side.
	inline constexpr std::uint32_t MaxScreenMaskSize = 2048;

	// A game's mask over the ground (docs/VisualQualityDesign.md, V8): a grid of values laid over a rectangle of the
	// world's XY plane that every surface on the screen looks its place up in, darkening and graying the places the
	// grid hides. Fog of war is the main use: the game writes what its players can see, and the engine draws it. The
	// grid is filtered between its values, so a coarse grid (a value per metre or two) still gives soft edges, and
	// places outside the rectangle take the value at its nearest edge. Lit and unlit surfaces are masked, after the
	// height fog; the sky, sprites and the UI are not.
	struct ScreenMask
	{
		// The rectangle the grid covers, in world metres: its corner with the lowest X and Y, and its size.
		float MinX = 0.0f;
		float MinY = 0.0f;
		float SizeX = 1.0f;
		float SizeY = 1.0f;
		// The grid's size, 1 to MaxScreenMaskSize on each side.
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		// Width x Height values, row by row from the lowest Y, each row from the lowest X: 255 shows a place as it is,
		// 0 hides it fully, and values between blend (for example about 100 for explored ground no unit sees now).
		std::span<const std::uint8_t> Values;
		// How a fully hidden place looks: its brightness, 0 (black) to 1, and its color saturation, 0 (gray) to 1.
		float HiddenBrightness = 0.0f;
		float HiddenSaturation = 0.0f;
	};
}
