#include "Renderer/Vulkan/VulkanDrawQueue.hpp"
#include "Raven/Renderer/LightUnits.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace Raven
{
	namespace
	{
		// Solves View(3x3) * position = -translation, so any invertible affine view works.
		Vec4 CameraPosition(const Mat4& view)
		{
			const auto m = [&view](std::size_t row, std::size_t column) { return view(row, column); };
			const float determinant =
				m(0, 0) * (m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1)) -
				m(0, 1) * (m(1, 0) * m(2, 2) - m(1, 2) * m(2, 0)) +
				m(0, 2) * (m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0));
			if (!std::isfinite(determinant) || determinant == 0.0f)
				return { 0.0f, 0.0f, 0.0f, 1.0f };
			const float b0 = -m(0, 3), b1 = -m(1, 3), b2 = -m(2, 3);
			const float x = (b0 * (m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1)) -
				m(0, 1) * (b1 * m(2, 2) - m(1, 2) * b2) + m(0, 2) * (b1 * m(2, 1) - m(1, 1) * b2)) / determinant;
			const float y = (m(0, 0) * (b1 * m(2, 2) - m(1, 2) * b2) -
				b0 * (m(1, 0) * m(2, 2) - m(1, 2) * m(2, 0)) + m(0, 2) * (m(1, 0) * b2 - b1 * m(2, 0))) / determinant;
			const float z = (m(0, 0) * (m(1, 1) * b2 - b1 * m(2, 1)) -
				m(0, 1) * (m(1, 0) * b2 - b1 * m(2, 0)) + b0 * (m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0))) / determinant;
			return { x, y, z, 1.0f };
		}
	}

	void BuildVulkanDrawQueue(VulkanDrawQueue& queue, const Mat4& view, const Mat4& projection,
		const SceneLighting& lighting, const ShadowSettings& shadows, bool depthClamp, std::optional<ShadowSpan> span,
		const VulkanTemporalView& temporal, float seconds, float delta)
	{
		lighting.Validate();
		const auto direction = Normalize(lighting.Direction);
		const auto sun = ColorFromTemperature(lighting.SunTemperature) * lighting.SunIlluminance;
		const auto sky = ColorFromTemperature(lighting.SkyTemperature) * lighting.SkyLuminance;
		// The jitter moves clip x and y by a fraction of a pixel: x' = x + jitter * w.
		const Mat4 unjittered = projection * view;
		Mat4 jitter = Mat4::Identity();
		const float jitterX = 2.0f * temporal.JitterX / static_cast<float>(std::max(temporal.Width, 1u));
		const float jitterY = 2.0f * temporal.JitterY / static_cast<float>(std::max(temporal.Height, 1u));
		jitter(0, 3) = jitterX;
		jitter(1, 3) = jitterY;
		const Mat4 viewProjection = jitter * unjittered;
		queue.UnjitteredViewProjection = unjittered;
		queue.Projection = projection;
		queue.ResetHistory = !temporal.Previous.has_value();
		queue.Frame = FrameUniformData{ viewProjection, view, CameraPosition(view),
			{ direction.X, direction.Y, direction.Z, 0.0f },
			{ sun.X, sun.Y, sun.Z, lighting.SunIlluminance },
			{ sky.X, sky.Y, sky.Z, 0.0f },
			{ ExposureFromEv100(lighting.ExposureEv100), lighting.ExposureEv100, 0.0f, 0.0f },
			{ seconds, delta, 0.0f, 0.0f } };

		// A sun without light casts no shadow.
		auto settings = shadows;
		if (!(lighting.SunIlluminance > 0.0f))
			settings.Cascades = 0;
		queue.Shadows = ComputeShadowCascades(view, projection, direction, settings, depthClamp, span);
		auto& frame = queue.Frame;
		const auto& cascades = queue.Shadows;
		for (std::uint32_t index = 0; index < MaxShadowCascades; ++index)
			frame.ShadowViewProjection[index] = cascades.ViewProjection[index];
		frame.ShadowEnds = { cascades.Ends[0], cascades.Ends[1], cascades.Ends[2], cascades.Ends[3] };
		frame.ShadowBlendStarts = { cascades.BlendStarts[0], cascades.BlendStarts[1], cascades.BlendStarts[2],
			cascades.BlendStarts[3] };
		frame.ShadowTexels = { cascades.TexelSizes[0], cascades.TexelSizes[1], cascades.TexelSizes[2],
			cascades.TexelSizes[3] };
		// The atlas holds two cascades along each side.
		const float atlasSize = static_cast<float>(settings.Resolution * 2);
		frame.Shadow = { 0.0f, std::bit_cast<float>(cascades.Count), 1.0f / atlasSize, 0.5f };
		frame.Debug = {};
		frame.PreviousViewProjection = temporal.Previous.value_or(unjittered);

		// The sky: a photograph turned so its sun lies where the scene's is and scaled to SkyLuminance, or the
		// atmosphere computed for the sun. A photograph still loading leaves the even sky light.
		const Vec3 toward{ -direction.X, -direction.Y, -direction.Z };
		queue.SunIlluminance = lighting.SunIlluminance;
		queue.Look = lighting.Look;
		// Height fog (docs/VisualQualityDesign.md, V7).
		const auto& fog = lighting.Fog;
		frame.Fog = { fog.Extinction, fog.HeightFalloff, fog.BaseHeight, fog.SunScattering };
		frame.FogColor = { fog.Albedo.X, fog.Albedo.Y, fog.Albedo.Z, 0.0f };
		// The outline pass's depth test turns depths into metres (V8); the renderer's Upload adds the scene depth's element.
		frame.Outline = { 0.0f, 0.0f, projection(2, 2), projection(2, 3) };
		// The game's screen mask (V8).
		const auto& mask = lighting.Mask;
		frame.Mask = { std::bit_cast<float>(mask.Texture), mask.HiddenBrightness, mask.HiddenSaturation, 0.0f };
		frame.MaskArea = { mask.MinX, mask.MinY, mask.InverseSizeX, mask.InverseSizeY };
		queue.LocalLights = lighting.LocalLights;
		queue.Decals = lighting.Decals;
		// The local lights' grid (V6): tiles of a sixteenth of the width and a ninth of the height. The renderer's Upload
		// fits the depth slices (Clusters x and y) to the listed lights' depths.
		{
			const bool perspective = projection(3, 2) != 0.0f;
			float nearPlane = 0.1f;
			float farPlane = 100.0f;
			if (perspective)
			{
				nearPlane = projection(2, 3) / (1.0f + projection(2, 2));
				farPlane = projection(2, 3) / projection(2, 2);
			}
			else if (projection(2, 2) != 0.0f)
			{
				farPlane = projection(2, 3) / projection(2, 2);
				nearPlane = farPlane - 1.0f / projection(2, 2);
			}
			nearPlane = std::max(nearPlane, 0.01f);
			farPlane = std::max(farPlane, nearPlane * 2.0f);
			const auto width = std::max(temporal.Width, 1u);
			const auto height = std::max(temporal.Height, 1u);
			frame.Clusters = { 0.0f, 0.0f,
				static_cast<float>((width + ClusterTilesX - 1) / ClusterTilesX),
				static_cast<float>((height + ClusterTilesY - 1) / ClusterTilesY) };
			frame.ClusterProjection = { projection(0, 0), projection(1, 1), nearPlane, farPlane };
			frame.LocalLights = { 0.0f, std::bit_cast<float>(perspective ? 1u : 0u), 0.0f, 0.0f };
		}
		queue.Environment.reset();
		if (!lighting.UsesSkyImage || lighting.Sky)
		{
			VulkanEnvironment::Inputs environment;
			environment.Sun = toward;
			environment.SunIlluminance = lighting.SunIlluminance;
			environment.SunColor = ColorFromTemperature(lighting.SunTemperature);
			if (lighting.Sky)
			{
				const auto& photo = *lighting.Sky;
				environment.Photo = lighting.Sky;
				environment.PhotoScale = lighting.SkyLuminance / std::max(photo.AverageLuminance, 1.0e-6f);
				const float turn = std::atan2(photo.SunDirection.Y, photo.SunDirection.X) - std::atan2(toward.Y, toward.X);
				environment.RotationCos = std::cos(turn);
				environment.RotationSin = std::sin(turn);
			}
			queue.Environment = environment;
		}
		frame.Jitter = { jitterX, jitterY, 1.0f / static_cast<float>(std::max(temporal.Width, 1u)),
			1.0f / static_cast<float>(std::max(temporal.Height, 1u)) };
	}
}
