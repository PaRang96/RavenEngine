// Equirectangular images (the sky's photograph and maps, docs/VisualQualityDesign.md, V4): u = 0.5 looks along
// +X, azimuth grows toward +Y as u decreases, v = 0 is the zenith (Raven/Renderer/SkyImage.hpp). Directions are in
// world space, Z up.
#ifndef RAVEN_EQUIRECT_HLSLI
#define RAVEN_EQUIRECT_HLSLI

#include "Raven/Bindless.hlsli"
#include "Raven/Brdf.hlsli"

float2 RavenEquirectUv(float3 direction)
{
	const float azimuth = atan2(direction.y, direction.x);
	return float2(0.5 - azimuth / (2.0 * RavenPi), acos(clamp(direction.z, -1.0, 1.0)) / RavenPi);
}

float3 RavenEquirectDirection(float2 uv)
{
	const float azimuth = (0.5 - uv.x) * 2.0 * RavenPi;
	const float zenith = uv.y * RavenPi;
	return float3(cos(azimuth) * sin(zenith), sin(azimuth) * sin(zenith), cos(zenith));
}

// An equirectangular image at a direction and level of detail. The repeating sampler wraps the seam; v stays
// half a texel inside the poles, so they do not blend with the opposite pole.
float3 RavenSampleEquirect(uint element, float3 direction, float lod)
{
	float2 uv = RavenEquirectUv(direction);
	uint width;
	uint height;
	uint levels;
	RavenTextures[NonUniformResourceIndex(element)].GetDimensions(0, width, height, levels);
	const float rows = max(float(height) * exp2(-lod), 1.0);
	uv.y = clamp(uv.y, 0.5 / rows, 1.0 - 0.5 / rows);
	return RavenTextures[NonUniformResourceIndex(element)].SampleLevel(RavenSamplers[1], uv, lod).rgb;
}

#endif
