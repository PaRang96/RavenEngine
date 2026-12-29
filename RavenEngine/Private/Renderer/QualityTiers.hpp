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
		// Ambient occlusion is traced at the scene's render size divided by this.
		std::uint32_t AmbientDivisor = 2;
		// Bloom's chain: levels from half the scene's render size down, at most RAVEN_BLOOM_LEVELS.
		std::uint32_t BloomLevels = RAVEN_BLOOM_LEVELS;
		// The nearest local lights that cast shadows and draw them each frame.
		std::uint32_t ShadowedLights = 8;
		// Local lights' shadow edges: the 3 x 3 filter the sun uses, or one bilinear lookup, harder and cheaper.
		bool SoftLocalShadows = true;
		// Whether the voxel copy GI traces through is kept (docs/GlobalIlluminationDesign.md, T7, G1): low quality is
		// today's look. The voxel view keeps it at any tier while it is shown.
		bool Voxels = true;
		// The share of a level one frame's fill may take (G7): a change reaching more of it is filled a slab a frame,
		// which bounds the voxel pass when much of the scene moves. High fills a whole level at once; medium a quarter.
		std::uint32_t VoxelFillParts = 1;
		// The probe grids kept (T1, T7, G2), 0 with the voxel copy off, and how many probes trace each frame (T3), at most
		// RAVEN_PROBE_MAX_UPDATES. Medium keeps two grids and traces half as many. The probe view keeps them at any tier.
		std::uint32_t ProbeCascades = RAVEN_PROBE_CASCADES;
		std::uint32_t ProbeUpdates = RAVEN_PROBE_MAX_UPDATES;
		// Glossy reflections traced through the voxel copy (GI-C (b), GI-F, G5); they need the probes. They are traced at
		// ambient occlusion's size divided by ReflectionScale: medium's at a quarter of the scene's render size (GI-F, G6).
		bool Reflections = true;
		std::uint32_t ReflectionScale = 1;
		// Pixels a mesh's simpler LOD may stray from the full mesh where the camera draws it (docs/CrowdsDesign.md, CR2);
		// 0 draws every mesh in full, in the shadow and voxel views too.
		float LodError = 1.5f;
		// Whether the camera leaves out meshes its depth hides (docs/CrowdsDesign.md, section 21), at every tier.
		bool Occlusion = true;
		// The frame rate the tier is designed for (GraphicsQuality, RendererConfig.hpp). The automatic render scale never
		// aims higher: a faster display does not take pixels away from a tier that was not meant to reach its rate.
		double TargetFrameRate = 60.0;
	};

	// The tier for quality, as config lets it be: with GlobalIllumination off, no probes outside the probe view, a
	// given LodError in place of the tier's, and occlusion culling as config has it.
	constexpr QualityTier GetQualityTier(GraphicsQuality quality, const RendererConfig& config) noexcept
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
			tier.LodError = 3.0f;
			tier.SoftLocalShadows = false;
			tier.Voxels = false;
			tier.ProbeCascades = 0;
			tier.ProbeUpdates = 0;
			tier.Reflections = false;
			// Medium's: the tier states no rate of its own (docs/VisualQualityDesign.md, Render scale).
			tier.TargetFrameRate = 120.0;
			break;
		case GraphicsQuality::Medium:
			tier.Sun.Distance = 100.0f;
			tier.Sun.Resolution = 1024;
			tier.BloomLevels = 5;
			tier.ShadowedLights = 4;
			tier.LodError = 2.0f;
			tier.ProbeCascades = 2;
			tier.ProbeUpdates = RAVEN_PROBE_MAX_UPDATES / 2;
			tier.ReflectionScale = 2;
			tier.VoxelFillParts = 4;
			tier.TargetFrameRate = 120.0;
			break;
		case GraphicsQuality::High:
			break;
		}
		tier.LodError = config.LodError.value_or(tier.LodError);
		tier.Occlusion = config.OcclusionCulling;
		if (!config.GlobalIllumination)
		{
			tier.ProbeCascades = tier.ProbeUpdates = 0;
			tier.Reflections = false;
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
