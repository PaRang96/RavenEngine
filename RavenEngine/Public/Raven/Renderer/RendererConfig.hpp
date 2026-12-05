#pragma once

#include <cstdint>

namespace Raven
{
	// How finished frames reach the display. Fifo waits for vertical blank and is always
	// available. Mailbox and Immediate do not limit the frame rate; an unsupported request
	// falls back to Fifo with a log line.
	enum class PresentMode
	{
		Fifo, Mailbox, Immediate,
	};

	// Which device type the GPU selection ranks first. Other usable devices remain fallbacks.
	enum class GpuPreference
	{
		Discrete, Integrated,
	};

	// How edges are smoothed (docs/VisualQualityDesign.md, V-C). Temporal blends each frame with earlier,
	// jittered ones; Smaa finds and blends edges within each frame, sharper but blind to detail smaller than a
	// pixel; None draws every frame alone, so a still view gives identical frames (screenshot checks).
	enum class AntiAliasing
	{
		Temporal, Smaa, None,
	};

	// The quality tiers players choose (docs/VisualQualityDesign.md, T15, V10): they set the sun's shadow detail and
	// distance, the ambient occlusion resolution, bloom's steps and how many local lights cast shadows and how soft
	// those are. High is every effect at full quality, the 60 FPS target at 2560 x 1440 on the minimum-spec laptop;
	// Medium is the 120 FPS target.
	enum class GraphicsQuality : std::uint8_t
	{
		Low, Medium, High,
	};

	// What a game's settings menu reads and sets (GameServices::SetGraphicsSettings): the quality tier and, apart
	// from it, the anti-aliasing.
	struct GraphicsSettings
	{
		GraphicsQuality Quality = GraphicsQuality::High;
		AntiAliasing Smoothing = AntiAliasing::Temporal;

		friend bool operator==(const GraphicsSettings&, const GraphicsSettings&) = default;
	};

	struct RendererConfig
	{
		PresentMode Present = PresentMode::Fifo;
		GpuPreference Gpu = GpuPreference::Discrete;
		GraphicsSettings Graphics;
	};
}
