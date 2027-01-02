// The light a ray through the voxel copy brings back (docs/GlobalIlluminationDesign.md, T5, G2, G4, G5), for the probes'
// rays (ProbeTrace.comp.hlsl); the reflections' share its parts (Reflections.comp.hlsl). Where a ray hits, the light leaving
// the voxel toward it: its colour times the sun where the sun reaches it (a second walk toward the sun), the local lights
// that reach it (a walk toward each), and the probes' own light there, which carries earlier bounces, plus the light the
// voxel emits. Where it hits nothing, the sky. Every walk goes through the tracer contract (Raven/SceneTrace.hlsli, GI-G
// step 5). Include after the frame uniform, the local lights, Raven/SceneTrace.hlsli and Raven/Probes.hlsli.
#ifndef RAVEN_VOXEL_LIGHT_HLSLI
#define RAVEN_VOXEL_LIGHT_HLSLI

#include "Raven/Brdf.hlsli"
#include "Raven/Equirect.hlsli"
#include "LightShapes.hlsli"

// How blurred the sky a probe's or a screen probe's ray misses into is (RavenVoxelSky): each ray stands for a wide cone.
static const float RavenVoxelSkyBlur = 0.6;

// The sky's light along a direction: its reflection map at a level of detail from 0 (sharp) to 1 (the most blurred), or
// the even sky before the maps exist.
float3 RavenVoxelSky(float3 direction, float blur)
{
	const uint reflections = asuint(RavenFrameData.Environment.x);
	if (reflections == 0u)
		return RavenFrameData.SkyLuminance.rgb;
	const float levels = float(asuint(RavenFrameData.Environment.w));
	return RavenSampleEquirect(reflections, direction, blur * (levels - 1.0));
}

// The light the local lights give a surface, over pi as the sun's term is (G4): each that reaches it and that it faces,
// unless the voxel copy blocks the way. The walk toward a light stops short of it by its size and half a metre, so the
// lamp around it does not hide it. A voxel face stands for its whole voxel, so no light counts as nearer than half a
// voxel: a lamp inside the voxel would otherwise light it without bound.
float3 RavenVoxelLocalLight(float3 surface, float3 n, float size)
{
	const uint count = asuint(RavenFrameData.Probes.z);
	const float3 start = surface + n * (0.5 * size);
	float3 result = 0.0;
	for (uint index = 0; index < count; ++index)
	{
		const RavenLightData light = RavenLights[index];
		const float3 toLight = light.PositionRange.xyz - surface;
		const float distanceSquared = dot(toLight, toLight);
		const float falloff = RavenLightFalloff(max(distanceSquared, 0.25 * size * size), light.PositionRange.w);
		if (falloff <= 0.0)
			continue;
		const float distance = sqrt(distanceSquared);
		const float3 l = toLight / max(distance, 1.0e-4);
		const uint shape = asuint(light.Color.w);
		float irradiance;
		if (shape == RAVEN_LIGHT_RECT)
		{
			if (dot(-toLight, light.Forward.xyz) <= 0.0)
				continue;
			float3 corners[4];
			RavenRectangleCorners(light, corners);
			irradiance = RavenRectangleIrradiance(surface, n, corners) * falloff * distanceSquared;
		}
		else
		{
			irradiance = falloff * saturate(dot(n, l));
			if (shape == RAVEN_LIGHT_SPOT)
			{
				const float cone = saturate((dot(-l, light.Forward.xyz) - light.Cone.x) * light.Cone.y);
				irradiance *= cone * cone;
			}
		}
		if (irradiance <= 0.0)
			continue;
		const float reach = distance - max(light.Forward.w, 0.0) - 0.5;
		if (reach > 0.0 && RavenSceneBlocked(start, l, reach))
			continue;
		result += light.Color.rgb * irradiance;
	}
	return result / RavenPi;
}

// Whether the sun reaches a voxel face: a walk toward it from the middle of the empty voxel in front of the face.
bool RavenVoxelSunReaches(float3 surface, float3 n, float size)
{
	return !RavenSceneBlocked(surface + n * (0.5 * size), -RavenFrameData.SunDirection.xyz, RAVEN_VOXEL_TRACE_LIMIT);
}

// The light leaving a hit surface back along the ray that found it, from origin along direction; with the light other
// surfaces bounce onto it, from the probes, where bounce is set.
float3 RavenVoxelHitLight(float3 origin, float3 direction, RavenSceneHit hit, bool bounce)
{
	const float3 surface = origin + direction * hit.Distance;
	const float3 n = hit.Normal;
	const float size = RavenSceneSurfaceSize(hit);
	const float facing = saturate(dot(n, -RavenFrameData.SunDirection.xyz));
	float3 light = 0.0;
	if (facing > 0.0 && RavenVoxelSunReaches(surface, n, size))
		light = RavenFrameData.SunIlluminance.rgb * facing / RavenPi;
	light += RavenVoxelLocalLight(surface, n, size);
	if (bounce)
		light += RavenProbeIrradiance(surface, n, -direction).Irradiance;
	return RavenSceneAlbedo(hit) * light + RavenSceneEmission(hit);
}

#endif
