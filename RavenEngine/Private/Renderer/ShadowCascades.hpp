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
		// Whether the cascades cover only the depth range the camera drew (ShadowFit), when it is known.
		bool FitToView = true;
	};

	// The nearest and farthest depth the camera drew in a recent frame, as raw reverse-Z depth: larger is
	// nearer. A high camera sees ground only from some distance on, and the cascades start there.
	struct ShadowFit
	{
		float Nearest = 1.0f;
		float Farthest = 0.0f;
	};

	// The range the cascades follow: everything drawn in the last few seconds. A unit passing the camera, or a gap to the
	// horizon, moves a single frame's range by many steps, and each step gives every shadow other texels (CR4).
	class ShadowFitHold
	{
	public:
		// Widens at once to hold `drawn`; narrows once nothing in the last HoldSeconds to twice that needed the width.
		ShadowFit Follow(ShadowFit drawn, float seconds) noexcept;
		// After a cut, which shows another place.
		void Reset() noexcept { *this = {}; }

	private:
		static constexpr float HoldSeconds = 2.0f;
		std::optional<ShadowFit> m_Current;
		std::optional<ShadowFit> m_Before;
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
	// the camera moves nor changes size when it turns. With a fit, the split covers the drawn depth range,
	// widened by a margin and rounded to steps of a fifth, so it changes only when the view changes
	// noticeably. sunDirection is the sun's travel direction. Returns no cascades when the view or the
	// direction cannot carry a shadow, or when everything drawn lies beyond the shadow's distance.
	ShadowCascades ComputeShadowCascades(const Mat4& view, const Mat4& projection, Vec3 sunDirection,
		const ShadowSettings& settings, bool depthClamp, std::optional<ShadowFit> fit = std::nullopt);
}
