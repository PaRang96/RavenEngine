// The probe update's first pass (docs/GlobalIlluminationDesign.md, T3, T5, G2): one group per updated probe, one thread
// per ray. Each ray walks the voxel copy from the probe. Where it hits, the light leaving the voxel toward the probe:
// its colour times the sun where the sun reaches it (a second walk toward the sun) and the probes' own light there,
// which carries earlier bounces, plus the light the voxel emits. Where it hits nothing, the sky. The blend pass turns
// the rays into the probe's maps.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

#include "Raven/Brdf.hlsli"
#include "Raven/Equirect.hlsli"
#include "Raven/Voxels.hlsli"
#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"

// Metres a ray may go: past every level of the copy, so the walk ends where the copy does.
static const float TraceLimit = 1.0e4;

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

[numthreads(RAVEN_PROBE_RAYS, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const float3 origin = float3(RavenProbeCell(cascade, slot)) * RavenFrameData.ProbeCascades[cascade].w;
	const float3 direction = RavenProbeRayDirection(ray, RavenProbeUpdate.Rotation);
	const RavenVoxelHit hit = RavenTraceVoxels(origin, direction, TraceLimit, RavenFrameData.VoxelLevels);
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
			const RavenVoxelHit blocker = RavenTraceVoxels(surface + n * (0.5 * size), toSun, TraceLimit,
				RavenFrameData.VoxelLevels);
			if (!blocker.Hit)
				light = RavenFrameData.SunIlluminance.rgb * facing / RavenPi;
		}
		light += RavenProbeIrradiance(surface, n, -direction).rgb;
		radiance = RavenLoadVoxel(hit.Level, hit.Cell).rgb * light + RavenLoadVoxelEmission(hit.Level, hit.Cell);
	}
	RavenProbeRays[group.x * RAVEN_PROBE_RAYS + ray] = float4(radiance, hit.Distance);
}
