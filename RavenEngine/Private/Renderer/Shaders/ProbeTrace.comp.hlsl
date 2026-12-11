// The probe update's first pass (docs/GlobalIlluminationDesign.md, T3, T5, G2): one group per updated probe, one thread
// per ray. Each ray walks the voxel copy from the probe. Where it hits, the light leaving the voxel toward the probe:
// its colour times the sun where the sun reaches it (a second walk toward the sun), the local lights that reach it
// (G4, a walk toward each), and the probes' own light there, which carries earlier bounces, plus the light the voxel
// emits. Where it hits nothing, the sky. The blend pass turns
// the rays into the probe's maps.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
// The frame's local lights: those reaching the view, then those reaching only the probe grids (G4).
[[vk::binding(1, 1)]] StructuredBuffer<RavenLightData> RavenLights;

#include "Raven/Brdf.hlsli"
#include "Raven/Equirect.hlsli"
#include "Raven/Voxels.hlsli"
#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"
#include "LightShapes.hlsli"


// The sky's light along a direction: its reflection map, blurred about as much as one ray of an update stands for,
// or the even sky before the maps exist.
float3 SkyRadiance(float3 direction)
{
	const uint reflections = asuint(RavenFrameData.Environment.x);
	if (reflections == 0u)
		return RavenFrameData.SkyLuminance.rgb;
	const float levels = float(asuint(RavenFrameData.Environment.w));
	return RavenSampleEquirect(reflections, direction, 0.6 * (levels - 1.0));
}

// The light the local lights give a surface, over pi as the sun's term is (G4): each that reaches it and that it faces,
// unless the voxel copy blocks the way. The walk toward a light stops short of it by its size and half a metre, so the
// lamp around it does not hide it. A voxel face stands for its whole voxel, so no light counts as nearer than half a
// voxel: a lamp inside the voxel would otherwise light it without bound.
float3 LocalLight(float3 surface, float3 n, float size)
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
		if (reach > 0.0 && RavenTraceVoxels(start, l, reach, RavenFrameData.VoxelLevels).Hit)
			continue;
		result += light.Color.rgb * irradiance;
	}
	return result / RavenPi;
}

[numthreads(RAVEN_PROBE_RAYS, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const float3 origin = float3(RavenProbeCell(cascade, slot)) * RavenFrameData.ProbeCascades[cascade].w;
	const float3 direction = RavenProbeRayDirection(ray, RavenProbeUpdate.Rotation);
	const RavenVoxelHit hit = RavenTraceVoxels(origin, direction, RavenProbeTraceLimit, RavenFrameData.VoxelLevels);
	float3 radiance;
	if (!hit.Hit)
		radiance = SkyRadiance(direction);
	else
	{
		const float3 surface = origin + direction * hit.Distance;
		const float3 n = hit.Normal;
		const float3 toSun = -RavenFrameData.SunDirection.xyz;
		const float facing = saturate(dot(n, toSun));
		float3 light = 0.0;
		if (facing > 0.0)
		{
			// From the middle of the empty voxel in front of the face.
			const float size = RavenFrameData.VoxelLevels[hit.Level].w;
			const RavenVoxelHit blocker = RavenTraceVoxels(surface + n * (0.5 * size), toSun, RavenProbeTraceLimit,
				RavenFrameData.VoxelLevels);
			if (!blocker.Hit)
				light = RavenFrameData.SunIlluminance.rgb * facing / RavenPi;
		}
		light += LocalLight(surface, n, RavenFrameData.VoxelLevels[hit.Level].w);
		light += RavenProbeIrradiance(surface, n, -direction).Irradiance;
		radiance = RavenLoadVoxel(hit.Level, hit.Cell).rgb * light + RavenLoadVoxelEmission(hit.Level, hit.Cell);
	}
	RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(radiance, hit.Distance);
}
