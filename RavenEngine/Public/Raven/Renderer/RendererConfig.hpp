#pragma once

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

	struct RendererConfig
	{
		PresentMode Present = PresentMode::Fifo;
		GpuPreference Gpu = GpuPreference::Discrete;
		AntiAliasing Smoothing = AntiAliasing::Temporal;
	};
}
