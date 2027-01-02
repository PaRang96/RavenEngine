#pragma once

#include <cstdint>
#include <optional>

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
	// pixel; None neither jitters nor blends frames, so with GI off, whose light reuses the previous frame in every
	// mode, a still view gives identical frames (screenshot checks).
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
	// from it, the anti-aliasing, its sharpening and the render scale.
	struct GraphicsSettings
	{
		GraphicsQuality Quality = GraphicsQuality::High;
		AntiAliasing Smoothing = AntiAliasing::Temporal;
		// How much the image is sharpened after temporal anti-aliasing, which softens it a little (V10): 0 for none,
		// 1 the most. Applies only with AntiAliasing::Temporal.
		float Sharpening = DefaultSharpening;
		// How much of the scene area the scene renders at along each axis before it is scaled to the output: 1 is every
		// pixel, MinRenderScale the least (below it the image is visibly soft). AutomaticRenderScale lets the renderer
		// choose from the drawable's size and what the display can show, on the platforms that enable it; elsewhere
		// automatic renders at 1.
		float RenderScale = AutomaticRenderScale;

		static constexpr float DefaultSharpening = 0.5f;
		static constexpr float AutomaticRenderScale = 0.0f;
		static constexpr float MinRenderScale = 0.5f;

		// True for values a renderer accepts: known enums, a sharpening from 0 to 1, and a render scale that is automatic
		// or from MinRenderScale to 1.
		bool IsValid() const noexcept
		{
			return Quality <= GraphicsQuality::High && Smoothing <= AntiAliasing::None && Sharpening >= 0.0f &&
				Sharpening <= 1.0f &&
				(RenderScale == AutomaticRenderScale || (RenderScale >= MinRenderScale && RenderScale <= 1.0f));
		}

		friend bool operator==(const GraphicsSettings&, const GraphicsSettings&) = default;
	};

	struct RendererConfig
	{
		PresentMode Present = PresentMode::Fifo;
		GpuPreference Gpu = GpuPreference::Discrete;
		GraphicsSettings Graphics;
		// Frame-rate cap for drawable frames; 0 means none, because FIFO presentation already
		// paces to the display. Mailbox and Immediate run uncapped unless this is set.
		double MaxFrameRate = 0.0;
		// Whether GI's probes trace and light the scene at the tiers that keep them (docs/GlobalIlluminationDesign.md, G2
		// to G4). Off leaves the voxel copy and the probe view; the probes' rays turn every frame, so only with it off
		// does a still view give identical frames (screenshot checks, as AntiAliasing::None).
		bool GlobalIllumination = true;
		// Pixels a mesh's simpler LOD may stray from the full mesh on screen (docs/CrowdsDesign.md, CR2), in place of the
		// quality tier's; 0 draws every mesh in full, to compare with.
		std::optional<float> LodError;
		// The side in pixels of the tiles GI's gather places a screen probe in (docs/GlobalIlluminationDesign.md, GI-G
		// steps 6 and 7), in place of the quality tier's: a multiple of ScreenProbeTileStep from MinScreenProbeTile to
		// MaxScreenProbeTile (IsScreenProbeTile), or 0, which lights the view from the probe grids alone. Another value
		// keeps the tier's, with a warning.
		std::optional<std::uint32_t> ScreenProbeTile;
		static constexpr std::uint32_t MinScreenProbeTile = 8;
		static constexpr std::uint32_t MaxScreenProbeTile = 32;
		static constexpr std::uint32_t ScreenProbeTileStep = 8;
		static constexpr bool IsScreenProbeTile(std::uint32_t tile) noexcept
		{
			return tile == 0 || (tile >= MinScreenProbeTile && tile <= MaxScreenProbeTile && tile % ScreenProbeTileStep == 0);
		}
		// Whether the camera leaves out what the depth it has drawn hides (docs/CrowdsDesign.md, section 21). Off draws
		// every mesh in the frustum, without the passes that test them, to compare with.
		bool OcclusionCulling = true;
	};
}
