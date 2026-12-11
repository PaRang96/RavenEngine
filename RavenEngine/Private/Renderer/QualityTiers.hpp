#pragma once

#include "Raven/Renderer/RendererConfig.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <cstdint>
#include <string_view>

namespace Raven
{
	// What each quality tier draws (docs/VisualQualityDesign.md, T15, V10). The owner chose what the tiers change
	// (V10 Q1); the values are delegated and measured in the V10 record.
	struct QualityTier
	{
		// The sun's cascades: how many, how far and how many texels each.
		ShadowSettings Sun;
		// Ambient occlusion is traced at the output's size divided by this.
		std::uint32_t AmbientDivisor = 2;
		// Bloom's chain: levels from half the output's size down, at most RAVEN_BLOOM_LEVELS.
		std::uint32_t BloomLevels = RAVEN_BLOOM_LEVELS;
		// The nearest local lights that cast shadows and draw them each frame.
		std::uint32_t ShadowedLights = 8;
		// Local lights' shadow edges: the 3 x 3 filter the sun uses, or one bilinear lookup, harder and cheaper.
		bool SoftLocalShadows = true;
		// Whether the voxel copy GI traces through is kept (docs/GlobalIlluminationDesign.md, T7, G1): low quality is
		// today's look. The voxel view keeps it at any tier while it is shown.
		bool Voxels = true;
	};

	constexpr QualityTier GetQualityTier(GraphicsQuality quality) noexcept
	{
		QualityTier tier;
		switch (quality)
		{
		case GraphicsQuality::Low:
			// Medium's reach with half the cascades: the target genres' raised cameras see ground farther than
			// 60 m, where a shorter reach left Overlook without sun shadows.
			tier.Sun.Cascades = 2;
			tier.Sun.Distance = 100.0f;
			tier.Sun.Resolution = 1024;
			tier.AmbientDivisor = 4;
			tier.BloomLevels = 4;
			tier.ShadowedLights = 2;
			tier.SoftLocalShadows = false;
			tier.Voxels = false;
			break;
		case GraphicsQuality::Medium:
			tier.Sun.Distance = 100.0f;
			tier.Sun.Resolution = 1024;
			tier.BloomLevels = 5;
			tier.ShadowedLights = 4;
			break;
		case GraphicsQuality::High:
			break;
		}
		return tier;
	}

	constexpr std::string_view GetQualityName(GraphicsQuality quality) noexcept
	{
		switch (quality)
		{
		case GraphicsQuality::Low:
			return "low";
		case GraphicsQuality::Medium:
			return "medium";
		case GraphicsQuality::High:
			break;
		}
		return "high";
	}

	constexpr std::string_view GetAntiAliasingName(AntiAliasing smoothing) noexcept
	{
		switch (smoothing)
		{
		case AntiAliasing::Smaa:
			return "SMAA";
		case AntiAliasing::None:
			return "none";
		case AntiAliasing::Temporal:
			break;
		}
		return "TAA";
	}
}
