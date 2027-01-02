#pragma once

#include "Raven/Math/Transform.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace Raven
{
	inline constexpr std::uint32_t MaxShadowCascades = 4;
	// A cascade's caster volume has at most five faces of the view slice and six silhouette planes.
	inline constexpr std::uint32_t MaxShadowCullPlanes = 12;

	// How the sun's shadow is split over the view (docs/VisualQualityDesign.md, T8). The quality settings
	// (T15) choose these values; the defaults are the high setting.
	struct ShadowSettings
	{
		// Zero turns the sun's shadow off.
		std::uint32_t Cascades = MaxShadowCascades;
		// Metres from the camera where the last cascade ends; never beyond the camera's far plane.
		float Distance = 150.0f;
		// 0 splits the distance evenly, 1 logarithmically; between blends the two.
		float SplitBlend = 0.8f;
		// The share of each cascade, at its far end, that fades into the next one.
		float BlendFraction = 0.1f;
		// Texels along each side of one cascade's square in the shadow atlas.
		std::uint32_t Resolution = 2048;
		// Whether the cascades cover only the depth range the camera drew (ShadowSpan), when it is known.
		bool FitToView = true;
	};

	// The nearest and farthest depth the camera drew in a recent frame, as raw reverse-Z depth: larger is
	// nearer. A high camera sees ground only from some distance on, and the cascades start there.
	struct ShadowFit
	{
		float Nearest = 1.0f;
		float Farthest = 0.0f;
	};

	// The view depths the cascades cover, in metres along the camera's forward axis.
	struct ShadowSpan
	{
		float Start = 0.0f;
		float End = 0.0f;
	};

	// The span the cascades follow (CR4): everything drawn in the last few seconds, widened by a margin for the drawn
	// range's age and rounded to steps of 2^(1/4), about a fifth. A unit passing the camera, or a gap to the horizon,
	// moves a single frame's range by many steps, and each step gives every shadow other texels.
	class ShadowFitHold
	{
	public:
		// Widens at once to hold `drawn`. Narrows once nothing in the last HoldSeconds to twice that needed the width, and
		// then only where an end moves in by NarrowSteps steps or more: units walking past a low camera move the nearest
		// depth back and forth by a step, which re-gridded every shadow every few seconds (docs/CrowdsDesign.md,
		// section 8). No span when the projection cannot place the drawn depths.
		std::optional<ShadowSpan> Follow(ShadowFit drawn, const Mat4& projection, float seconds) noexcept;
		// After a cut, which shows another place, and before a resize or a rebuild, which start the span from scratch.
		void Reset() noexcept { *this = {}; }

	private:
		static constexpr float HoldSeconds = 4.0f;
		static constexpr int NarrowSteps = 2;
		std::optional<ShadowFit> m_Current;
		std::optional<ShadowFit> m_Before;
		std::optional<ShadowSpan> m_Span;
		float m_Age = 0.0f;
	};

	// The sun's view of each cascade: world to clip, with reverse-Z depth (T5), so depth 1 is nearest the
	// sun. Clip x and y map to the cascade's square in the atlas with y downward, as Vulkan viewports do.
	struct ShadowCascades
	{
		std::uint32_t Count = 0;
		std::array<Mat4, MaxShadowCascades> ViewProjection{};
		// View depth, in metres along the camera's forward axis, where each cascade ends.
		std::array<float, MaxShadowCascades> Ends{};
		// View depth where each cascade starts fading into the next one, or out for the last.
		std::array<float, MaxShadowCascades> BlendStarts{};
		// Metres covered by one shadow texel in each cascade.
		std::array<float, MaxShadowCascades> TexelSizes{};
		// Each cascade's casters: the slice of the view it shades, stretched toward the sun, as planes
		// (x, y, z, w) with everything that can shade the slice on the side where dot + w >= 0. Culling with
		// them instead of the cascade's whole square skips casters whose shadow falls outside the view.
		std::array<std::array<Vec4, MaxShadowCullPlanes>, MaxShadowCascades> CullPlanes{};
		std::array<std::uint32_t, MaxShadowCascades> CullPlaneCounts{};
	};

	// Splits the camera's view into cascades and fits each with a sphere whose size depends only on the
	// camera's projection, centred on a texel of the cascade's grid, so the shadow neither shimmers when
	// the camera moves nor changes size when it turns. With a span (ShadowFitHold), the split covers it, within the
	// camera's near plane and the shadow's distance. sunDirection is the sun's travel direction. Returns no cascades
	// when the view or the direction cannot carry a shadow, or when everything drawn lies beyond the shadow's distance.
	ShadowCascades ComputeShadowCascades(const Mat4& view, const Mat4& projection, Vec3 sunDirection,
		const ShadowSettings& settings, bool depthClamp, std::optional<ShadowSpan> span = std::nullopt);
}
