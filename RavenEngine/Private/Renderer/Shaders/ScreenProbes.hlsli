// The screen probes of GI's gather (docs/GlobalIlluminationDesign.md, GI-G step 6): one probe on a surface the view
// shows in each tile of Constants.Tile x Constants.Tile pixels, placed anew each frame. Its rays
// (ScreenProbes.comp.hlsl) bring back the light around it; the filter (ScreenProbeFilter.comp.hlsl) blends each with its
// neighbours on the same surface, and the light pass (ProbeLight.comp.hlsl) spreads them over the tile's surfaces. Each
// probe keeps four texels in a row of the probes' image:
//   0: rgb the constant part of its light, a how much of the sky it sees;
//   1: rgb the light's change along x, a which of its tile's candidate pixels holds it (ScreenProbeCandidate), plus
//      ScreenProbeShared where the tile's block of 2 x 2 tiles shares one probe (negative for no probe);
//   2: rgb its change along y, a the probe's normal, octahedral x;
//   3: rgb its change along z, a the probe's normal, octahedral y.
// The light arriving at a surface of unit normal n, over pi as the probe grids keep it, is the constant part plus the
// changes times n's axes: a first-order spherical harmonic with the cosine lobe folded in (ScreenProbes.comp.hlsl).
// Include after ReducedSurface.hlsli.
#ifndef RAVEN_SCREEN_PROBES_HLSLI
#define RAVEN_SCREEN_PROBES_HLSLI

#include "Raven/Common.hlsli"
#include "Raven/Limits.hlsli"

static const uint ScreenProbeTexels = RAVEN_SCREEN_PROBE_TEXELS;
// Probes closer together than this many metres share one in each block of 2 x 2 tiles: near the camera a 16-pixel tile
// is a centimetre or two of surface, far finer than the finest voxel the rays walk, and the battle's close view took
// 2.3 ms.
static const float ScreenProbeSpacing = 0.25;
// A probe's candidate pixels, ScreenProbeColumns x ScreenProbeRows spread evenly over its tile or block, and their
// count, which marks a shared probe. The trace's threads each test one and send one ray, in the same grid of turns and
// rings (ScreenProbes.comp.hlsl). The tile's side is a multiple of both (RendererConfig's ScreenProbeTileStep), so the
// candidates cover it evenly.
static const uint ScreenProbeColumns = RAVEN_SCREEN_PROBE_COLUMNS;
static const uint ScreenProbeRows = RAVEN_SCREEN_PROBE_ROWS;
static const uint ScreenProbeShared = ScreenProbeColumns * ScreenProbeRows;
// The low bits that hold a candidate's cell where the trace picks one (ScreenProbes.comp.hlsl), under the distance it
// ranks them by; every cell must fit them (checked in VulkanProbes.cpp).
static const uint ScreenProbeCellBits = RAVEN_SCREEN_PROBE_CELL_BITS;
static const uint ScreenProbeCellMask = (1u << ScreenProbeCellBits) - 1u;
// How far off a probe's plane a surface may lie, in metres, before its weight falls to 1/e: a tenth of a metre near the
// camera and a hundredth of the distance more, where the depth is coarser. The light pass and the filter both use it.
static const float ScreenProbePlane = 0.1;
static const float ScreenProbePlanePerMetre = 0.01;

// The probes along each side of the view.
uint2 ScreenProbeTiles()
{
	return (uint2(Constants.Width, Constants.Height) + Constants.Tile - 1u) / Constants.Tile;
}

// The random numbers that place the probe of the tile or block whose first tile is tile, anew each frame.
uint ScreenProbeSeed(uint2 tile)
{
	return SurfaceHash(SurfaceHash(tile.x + tile.y * 65521u) ^ Constants.Frame);
}

// A probe's candidate pixel among the side x side pixels from corner: cell's place in an even grid over them, moved as
// the seed says within the grid's spacing. The pixel the seed wants most is among them.
uint2 ScreenProbeWanted(uint side, uint seed)
{
	return uint2(seed % side, (seed >> 16) % side);
}
int2 ScreenProbeCandidate(uint2 corner, uint side, uint seed, uint cell)
{
	const uint2 spacing = max(side / uint2(ScreenProbeColumns, ScreenProbeRows), 1u);
	const uint2 place = uint2(cell % ScreenProbeColumns, cell / ScreenProbeColumns) * spacing +
		ScreenProbeWanted(side, seed) % spacing;
	return int2(corner + min(place, side - 1u));
}

struct ScreenProbe
{
	bool Found;
	float3 Position;
	float3 Normal;
	// The light's constant part and the sky's share, then its changes along x, y and z.
	float4 Constant;
	float3 AlongX;
	float3 AlongY;
	float3 AlongZ;
};

ScreenProbe LoadScreenProbe(int2 tile)
{
	ScreenProbe probe;
	const int3 first = int3(tile.x * int(ScreenProbeTexels), tile.y, 0);
	const float4 along = RavenTextures[Constants.Probes].Load(first + int3(1, 0, 0));
	probe.Found = along.a >= 0.0;
	probe.Constant = RavenTextures[Constants.Probes].Load(first);
	const float4 alongY = RavenTextures[Constants.Probes].Load(first + int3(2, 0, 0));
	const float4 alongZ = RavenTextures[Constants.Probes].Load(first + int3(3, 0, 0));
	probe.AlongX = along.rgb;
	probe.AlongY = alongY.rgb;
	probe.AlongZ = alongZ.rgb;
	uint cell = uint(max(along.a, 0.0) + 0.5);
	const bool sharing = cell >= ScreenProbeShared;
	const uint2 lead = sharing ? uint2(tile) & ~1u : uint2(tile);
	const int2 pixel = ScreenProbeCandidate(lead * Constants.Tile, sharing ? 2u * Constants.Tile : Constants.Tile,
		ScreenProbeSeed(lead), cell % ScreenProbeShared);
	probe.Position = WorldAt(pixel, DepthAt(pixel));
	probe.Normal = RavenOctahedralDecode(float2(alongY.a, alongZ.a));
	return probe;
}

// The light a probe holds for a surface facing along normal.
float3 ScreenProbeIrradiance(ScreenProbe probe, float3 normal)
{
	return max(probe.Constant.rgb + probe.AlongX * normal.x + probe.AlongY * normal.y + probe.AlongZ * normal.z, 0.0);
}

// The probes' light at a surface, in rgb with the sky's share in alpha, from the four probes around its pixel, each by
// how near its tile is, how near the surface lies to its plane and how alike their normals face; covered is the sum of
// those weights, 0 to 1, so the caller falls back to the probe grids where no probe shares the surface.
float4 GatheredLight(ReducedSurface surface, int2 pixel, out float covered)
{
	const int2 last = int2(ScreenProbeTiles()) - 1;
	const float2 place = (float2(pixel) + 0.5) / float(Constants.Tile) - 0.5;
	const int2 base = int2(floor(place));
	const float2 between = place - float2(base);
	const float plane = ScreenProbePlane + ScreenProbePlanePerMetre * surface.Distance;
	float4 sum = 0.0;
	covered = 0.0;
	[unroll]
	for (uint corner = 0; corner < 4; ++corner)
	{
		const int2 offset = int2(corner & 1u, corner >> 1u);
		const ScreenProbe probe = LoadScreenProbe(clamp(base + offset, 0, last));
		if (!probe.Found)
			continue;
		const float2 bilinear = lerp(1.0 - between, between, float2(offset));
		const float facing = saturate(dot(surface.Normal, probe.Normal));
		const float facing2 = facing * facing;
		const float weight = bilinear.x * bilinear.y * facing2 * facing2 *
			exp(-abs(dot(surface.Position - probe.Position, probe.Normal)) / plane);
		sum += float4(ScreenProbeIrradiance(probe, surface.Normal), probe.Constant.a) * weight;
		covered += weight;
	}
	return covered > 1.0e-4 ? sum / covered : 0.0;
}

#endif
