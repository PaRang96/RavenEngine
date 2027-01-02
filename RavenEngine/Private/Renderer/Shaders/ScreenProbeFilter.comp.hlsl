// The screen probes' filter (docs/GlobalIlluminationDesign.md, GI-G step 6, ScreenProbes.hlsli): each probe's light
// blended with its neighbours' within FilterReach tiles, by how close each lies to its plane and how alike they face, so
// a probe of 32 rays reads as several hundred where the surface continues and keeps its own where it does not. Without
// it the close view of the Battle showed blotches a probe wide on the units' armour and the ground. A thread a probe;
// each blends the light and its sky share, keeps its own place and normal, and writes its four texels.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
[[vk::binding(0, 2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

#include "ReducedSurface.hlsli"
#include "ScreenProbes.hlsli"

// Tiles on each side whose probes a probe blends with.
static const int FilterReach = 1;

// 8 x 8 threads, VulkanProbes::SurfaceGroupSide.
[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const int2 tiles = int2(ScreenProbeTiles());
	const int2 tile = int2(id.xy);
	if (any(tile >= tiles))
		return;
	const int3 first = int3(tile.x * int(ScreenProbeTexels), tile.y, 0);
	const float4 own1 = RavenTextures[Constants.Probes].Load(first + int3(1, 0, 0));
	const float4 own2 = RavenTextures[Constants.Probes].Load(first + int3(2, 0, 0));
	const float4 own3 = RavenTextures[Constants.Probes].Load(first + int3(3, 0, 0));
	const int2 row = int2(first.xy);
	const ScreenProbe probe = LoadScreenProbe(tile);
	if (!probe.Found)
	{
		Output[row] = RavenTextures[Constants.Probes].Load(first);
		Output[row + int2(1, 0)] = own1;
		Output[row + int2(2, 0)] = own2;
		Output[row + int2(3, 0)] = own3;
		return;
	}
	const float plane = ScreenProbePlane + ScreenProbePlanePerMetre * distance(probe.Position,
		RavenSeenFrom(RavenFrameData, probe.Position));
	float4 constant = 0.0;
	float3 alongX = 0.0;
	float3 alongY = 0.0;
	float3 alongZ = 0.0;
	float weights = 0.0;
	[unroll]
	for (int y = -FilterReach; y <= FilterReach; ++y)
		[unroll]
		for (int x = -FilterReach; x <= FilterReach; ++x)
		{
			const int2 other = tile + int2(x, y);
			if (any(other < 0) || any(other >= tiles))
				continue;
			const ScreenProbe neighbour = LoadScreenProbe(other);
			if (!neighbour.Found)
				continue;
			// A tent over the tiles, the probe's own the heaviest.
			const float tent = float((FilterReach + 1 - abs(x)) * (FilterReach + 1 - abs(y)));
			const float facing = saturate(dot(probe.Normal, neighbour.Normal));
			const float facing2 = facing * facing;
			const float weight = tent * facing2 * facing2 *
				exp(-abs(dot(neighbour.Position - probe.Position, probe.Normal)) / plane);
			constant += neighbour.Constant * weight;
			alongX += neighbour.AlongX * weight;
			alongY += neighbour.AlongY * weight;
			alongZ += neighbour.AlongZ * weight;
			weights += weight;
		}
	// The probe's own weight is its tent's, so weights is never 0 here.
	const float scale = 1.0 / weights;
	Output[row] = constant * scale;
	Output[row + int2(1, 0)] = float4(alongX * scale, own1.a);
	Output[row + int2(2, 0)] = float4(alongY * scale, own2.a);
	Output[row + int2(3, 0)] = float4(alongZ * scale, own3.a);
}
