#include "Renderer/ShadowCascades.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Raven
{
	namespace
	{
		// Without depth clamping, the sun's near plane sits this far beyond each cascade's sphere, so
		// casters up to that height above the view still cast.
		constexpr float UnclampedCasterReach = 500.0f;

		bool IsFinite(Vec3 value) noexcept
		{
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// Fitted bounds move in steps of 2^(1/4), about a fifth, so small view changes keep the cascades.
		constexpr float StepsPerOctave = 4.0f;

		float StepDown(float value)
		{
			return std::exp2(std::floor(std::log2(value) * StepsPerOctave) / StepsPerOctave);
		}

		float StepUp(float value)
		{
			return std::exp2(std::ceil(std::log2(value) * StepsPerOctave) / StepsPerOctave);
		}

		// Whole steps from low up to high, both on the steps' grid.
		int StepsBetween(float low, float high)
		{
			return static_cast<int>(std::lround(std::log2(high / low) * StepsPerOctave));
		}

		// Raven's projections (Raven/Renderer/CameraView.hpp): perspective has -1 in row 3, column 2.
		bool IsPerspective(const Mat4& projection)
		{
			return projection(3, 2) != 0.0f;
		}

		// Metres along the view axis to a raw reverse-Z depth of the projection: raw 1 is its near plane, 0 its far one.
		std::optional<float> ViewDepthAt(const Mat4& projection, float raw)
		{
			const float depth = IsPerspective(projection) ? projection(2, 3) / (raw + projection(2, 2)) :
				(projection(2, 3) - raw) / projection(2, 2);
			return std::isfinite(depth) ? std::optional(depth) : std::nullopt;
		}

		struct Plane
		{
			Vec3 Normal;
			float W = 0.0f;
		};

		// The plane through a, b and c, facing inside, where center lies.
		bool PlaneFacing(Vec3 a, Vec3 b, Vec3 c, Vec3 inside, Plane& plane)
		{
			const auto normal = TryNormalize(Cross(b - a, c - a));
			if (!normal)
				return false;
			plane.Normal = *normal;
			plane.W = -Dot(plane.Normal, a);
			if (Dot(plane.Normal, inside) + plane.W < 0.0f)
			{
				plane.Normal = plane.Normal * -1.0f;
				plane.W = -plane.W;
			}
			return true;
		}

		// The view slice's corners: bit 0 picks right over left, bit 1 up over down, bit 2 far over near.
		// Its faces are numbered 2 * bit + value: the corners whose bit has that value.
		std::uint32_t CasterVolume(const std::array<Vec3, 8>& corners, Vec3 sunForward, float margin,
			std::array<Vec4, MaxShadowCullPlanes>& planes)
		{
			Vec3 center{};
			for (const auto& corner : corners)
				center = center + corner * 0.125f;
			std::array<Plane, 6> faces{};
			std::array<bool, 6> valid{};
			std::array<bool, 6> kept{};
			for (std::uint32_t bit = 0; bit < 3; ++bit)
				for (std::uint32_t value = 0; value < 2; ++value)
				{
					std::array<Vec3, 4> points{};
					std::uint32_t count = 0;
					for (std::uint32_t corner = 0; corner < 8; ++corner)
						if (((corner >> bit) & 1u) == value)
							points[count++] = corners[corner];
					const auto face = 2 * bit + value;
					valid[face] = PlaneFacing(points[0], points[1], points[2], center, faces[face]) ||
						PlaneFacing(points[0], points[1], points[3], center, faces[face]);
					// A face the sun shines in through bounds the casters; one it shines out through does
					// not, since casters beyond it, toward the sun, shade the slice.
					kept[face] = valid[face] && Dot(faces[face].Normal, sunForward) <= 0.0f;
				}
			std::uint32_t count = 0;
			const auto add = [&](const Plane& plane)
			{
				if (count < MaxShadowCullPlanes)
					planes[count++] = { plane.Normal.X, plane.Normal.Y, plane.Normal.Z, plane.W + margin };
			};
			for (std::uint32_t face = 0; face < 6; ++face)
				if (kept[face])
					add(faces[face]);
			// Silhouette edges, between a kept face and a dropped one, extend toward the sun.
			for (std::uint32_t corner = 0; corner < 8; ++corner)
				for (std::uint32_t bit = 0; bit < 3; ++bit)
				{
					if (((corner >> bit) & 1u) != 0)
						continue;
					const auto other = corner | (1u << bit);
					std::array<std::uint32_t, 2> adjacent{};
					std::uint32_t found = 0;
					for (std::uint32_t side = 0; side < 3; ++side)
						if (side != bit)
							adjacent[found++] = 2 * side + ((corner >> side) & 1u);
					if (kept[adjacent[0]] == kept[adjacent[1]])
						continue;
					Plane plane;
					if (PlaneFacing(corners[corner], corners[other], corners[corner] + sunForward, center, plane))
						add(plane);
				}
			return count;
		}

		// A receiver's normal offset plus the filter's reach stay within the casters drawn for it.
		static_assert(RAVEN_SHADOW_CASTER_MARGIN >=
			RAVEN_SHADOW_NORMAL_OFFSET + RAVEN_SHADOW_GRAZING_OFFSET + RAVEN_SHADOW_FILTER_REACH);

		// The fit is a few frames old, so it is widened toward the camera and away from it.
		constexpr float FitNearMargin = 0.8f;
		constexpr float FitFarMargin = 1.15f;
	}

	std::optional<ShadowSpan> ShadowFitHold::Follow(ShadowFit drawn, const Mat4& projection, float seconds) noexcept
	{
		const auto hold = [](ShadowFit range, const std::optional<ShadowFit>& other)
		{
			return other ? ShadowFit{ std::max(range.Nearest, other->Nearest), std::min(range.Farthest, other->Farthest) } : range;
		};
		m_Age += seconds;
		if (m_Age >= HoldSeconds)
		{
			m_Before = std::exchange(m_Current, std::nullopt);
			m_Age = 0.0f;
		}
		m_Current = hold(drawn, m_Current);
		const ShadowFit held = hold(*m_Current, m_Before);
		if (!(held.Nearest > 0.0f && held.Farthest > 0.0f && held.Nearest >= held.Farthest))
			return std::nullopt;
		const auto nearest = ViewDepthAt(projection, held.Nearest);
		const auto farthest = ViewDepthAt(projection, held.Farthest);
		if (!nearest || !farthest || !(*nearest > 0.0f) || !(*farthest >= *nearest))
			return std::nullopt;
		ShadowSpan span{ StepDown(*nearest * FitNearMargin), StepUp(*farthest * FitFarMargin) };
		// A nearer start or a farther end is taken at once; a narrower one only once it moves in far enough.
		if (m_Span)
		{
			if (span.Start > m_Span->Start && StepsBetween(m_Span->Start, span.Start) < NarrowSteps)
				span.Start = m_Span->Start;
			if (span.End < m_Span->End && StepsBetween(span.End, m_Span->End) < NarrowSteps)
				span.End = m_Span->End;
		}
		m_Span = span;
		return span;
	}

	ShadowCascades ComputeShadowCascades(const Mat4& view, const Mat4& projection, Vec3 sunDirection,
		const ShadowSettings& settings, bool depthClamp, std::optional<ShadowSpan> span)
	{
		ShadowCascades result;
		const auto count = std::min(settings.Cascades, MaxShadowCascades);
		if (count == 0 || settings.Resolution == 0 || !(settings.Distance > 0.0f) || !IsFinite(sunDirection) ||
			Dot(sunDirection, sunDirection) < 1.0e-8f)
			return result;

		// The camera's axes are the rows of its rigid view; its position undoes the translation.
		const Vec3 right{ view(0, 0), view(0, 1), view(0, 2) };
		const Vec3 up{ view(1, 0), view(1, 1), view(1, 2) };
		const Vec3 forward{ -view(2, 0), -view(2, 1), -view(2, 2) };
		const Vec3 position = (right * view(0, 3) + up * view(1, 3) - forward * view(2, 3)) * -1.0f;

		// The near and far planes are the view depths at raw depths 1 and 0 (reverse-Z).
		const bool perspective = IsPerspective(projection);
		const auto nearPlaneDepth = ViewDepthAt(projection, 1.0f);
		const auto farPlaneDepth = ViewDepthAt(projection, 0.0f);
		if (projection(0, 0) == 0.0f || projection(1, 1) == 0.0f || !nearPlaneDepth || !farPlaneDepth ||
			!(*farPlaneDepth > *nearPlaneDepth) || !IsFinite(position))
			return result;
		const float nearPlane = *nearPlaneDepth;
		const float farPlane = *farPlaneDepth;
		// Per metre of depth in perspective, or in metres for an orthographic view.
		const float spreadX = 1.0f / std::abs(projection(0, 0));
		const float spreadY = 1.0f / std::abs(projection(1, 1));
		float distance = std::min(settings.Distance, farPlane);
		if (!(distance > nearPlane))
			return result;
		float start = nearPlane;
		if (settings.FitToView && span)
		{
			start = std::max(nearPlane, span->Start);
			distance = std::min(distance, span->End);
			// Everything drawn is beyond the shadow's reach.
			if (!(distance > start))
				return result;
		}

		// Split ends: logarithmic splits keep near cascades sharp, even ones keep far cascades useful.
		const float blend = std::clamp(settings.SplitBlend, 0.0f, 1.0f);
		const float logNear = std::max(start, 0.01f);
		for (std::uint32_t index = 0; index < count; ++index)
		{
			const float share = static_cast<float>(index + 1) / static_cast<float>(count);
			const float logarithmic = logNear * std::pow(distance / logNear, share);
			const float even = start + (distance - start) * share;
			result.Ends[index] = blend * logarithmic + (1.0f - blend) * even;
		}
		result.Ends[count - 1] = distance;
		const float fade = std::clamp(settings.BlendFraction, 0.0f, 0.5f);
		for (std::uint32_t index = 0; index < count; ++index)
		{
			const float begin = index == 0 ? start : result.Ends[index - 1];
			result.BlendStarts[index] = result.Ends[index] - fade * (result.Ends[index] - begin);
		}

		// The sun's axes: it looks along its travel direction, with world up (or Y when the sun is overhead)
		// fixing the rotation, so the grid stays put while the camera moves.
		const Vec3 sunForward = Normalize(sunDirection);
		const Vec3 reference = std::abs(sunForward.Z) > 0.99f ? Vec3{ 0.0f, 1.0f, 0.0f } : Vec3{ 0.0f, 0.0f, 1.0f };
		const Vec3 sunRight = Normalize(Cross(sunForward, reference));
		const Vec3 sunUp = Cross(sunRight, sunForward);

		for (std::uint32_t index = 0; index < count; ++index)
		{
			// The cascade covers its own range and the previous cascade's fade, so a blended pixel finds
			// both.
			const float nearDepth = index == 0 ? start : result.BlendStarts[index - 1];
			const float farDepth = result.Ends[index];
			// The smallest sphere around the slice of the view between the two depths. It is centred on the
			// view axis, so its radius depends only on the projection.
			float centerDepth = 0.0f;
			float radius = 0.0f;
			if (perspective)
			{
				const float spread2 = spreadX * spreadX + spreadY * spreadY;
				centerDepth = std::min((nearDepth + farDepth) * (1.0f + spread2) * 0.5f, farDepth);
				const float nearReach = std::sqrt((centerDepth - nearDepth) * (centerDepth - nearDepth) +
					nearDepth * nearDepth * spread2);
				const float farReach = std::sqrt((farDepth - centerDepth) * (farDepth - centerDepth) +
					farDepth * farDepth * spread2);
				radius = std::max(nearReach, farReach);
			}
			else
			{
				centerDepth = (nearDepth + farDepth) * 0.5f;
				radius = std::sqrt((farDepth - nearDepth) * (farDepth - nearDepth) * 0.25f + spreadX * spreadX +
					spreadY * spreadY);
			}
			// Rounded up, so rounding in the camera's matrices never changes the texel size.
			radius = std::ceil(radius * 16.0f) / 16.0f;
			const Vec3 center = position + forward * centerDepth;

			// Centred on a texel of the cascade's grid, so a moving camera moves the shadow in whole texels.
			const float texel = 2.0f * radius / static_cast<float>(settings.Resolution);
			const float centerX = std::round(Dot(sunRight, center) / texel) * texel;
			const float centerY = std::round(Dot(sunUp, center) / texel) * texel;
			const float centerForward = Dot(sunForward, center);
			const float reach = depthClamp ? 0.0f : UnclampedCasterReach;
			const float nearSun = centerForward - radius - reach;
			const float farSun = centerForward + radius;
			const float range = farSun - nearSun;

			Mat4 matrix = Mat4::Identity();
			const float scale = 1.0f / radius;
			matrix(0, 0) = sunRight.X * scale;
			matrix(0, 1) = sunRight.Y * scale;
			matrix(0, 2) = sunRight.Z * scale;
			matrix(0, 3) = -centerX * scale;
			// Clip y grows downward in the atlas, like the texture's v.
			matrix(1, 0) = -sunUp.X * scale;
			matrix(1, 1) = -sunUp.Y * scale;
			matrix(1, 2) = -sunUp.Z * scale;
			matrix(1, 3) = centerY * scale;
			// Reverse-Z: 1 at the near plane toward the sun, 0 at the far plane.
			matrix(2, 0) = -sunForward.X / range;
			matrix(2, 1) = -sunForward.Y / range;
			matrix(2, 2) = -sunForward.Z / range;
			matrix(2, 3) = farSun / range;
			result.ViewProjection[index] = matrix;
			result.TexelSizes[index] = texel;

			// The slice's corners, for the caster volume; a few texels of margin cover the receivers' filter
			// and normal offset.
			std::array<Vec3, 8> corners{};
			for (std::uint32_t corner = 0; corner < 8; ++corner)
			{
				const float depth = (corner & 4u) != 0 ? farDepth : nearDepth;
				const float scaleX = perspective ? spreadX * depth : spreadX;
				const float scaleY = perspective ? spreadY * depth : spreadY;
				corners[corner] = position + forward * depth + right * ((corner & 1u) != 0 ? scaleX : -scaleX) +
					up * ((corner & 2u) != 0 ? scaleY : -scaleY);
			}
			result.CullPlaneCounts[index] = CasterVolume(corners, sunForward, RAVEN_SHADOW_CASTER_MARGIN * texel,
				result.CullPlanes[index]);
		}
		result.Count = count;
		return result;
	}
}
