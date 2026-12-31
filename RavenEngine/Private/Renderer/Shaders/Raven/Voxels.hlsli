// The voxel copy of the scene (docs/GlobalIlluminationDesign.md, T4, G1): RAVEN_VOXEL_LEVELS levels of
// RAVEN_VOXEL_RESOLUTION³ voxels around the camera, the finest RAVEN_VOXEL_SIZE metres and each level twice the one
// before. Every surface that falls in a voxel is written with atomics, so the result does not depend on the order the
// GPU draws them in and a level filled again looks the same: the colour is the running mean of the surfaces, 8 bits a
// channel with their count (at most 255) in the top byte, which is the voxel's coverage; the emitted light is the
// brightest surface's, as RGB9E5. The levels are separate images in separate bindings, so no shader indexes an array
// of images.
//
// Each level wraps in place (G5b): a voxel's texel is its cell counted from the world's origin, modulo the resolution,
// so a level that moves keeps every voxel it still covers where it is and fills only the cells it newly covers. The
// functions below take such world cells.
#ifndef RAVEN_VOXELS_HLSLI
#define RAVEN_VOXELS_HLSLI

#include "Common.hlsli"
#include "Limits.hlsli"
#include "VoxelLevels.hlsli"

[[vk::binding(RAVEN_VOXEL_ALBEDO + 0, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo0;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 1, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo1;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 2, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo2;
[[vk::binding(RAVEN_VOXEL_ALBEDO + 3, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelAlbedo3;
[[vk::binding(RAVEN_VOXEL_EMISSION + 0, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission0;
[[vk::binding(RAVEN_VOXEL_EMISSION + 1, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission1;
[[vk::binding(RAVEN_VOXEL_EMISSION + 2, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission2;
[[vk::binding(RAVEN_VOXEL_EMISSION + 3, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelEmission3;
[[vk::binding(RAVEN_VOXEL_BLOCKS + 0, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelBlocks0;
[[vk::binding(RAVEN_VOXEL_BLOCKS + 1, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelBlocks1;
[[vk::binding(RAVEN_VOXEL_BLOCKS + 2, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelBlocks2;
[[vk::binding(RAVEN_VOXEL_BLOCKS + 3, RAVEN_VOXEL_SET)]] [[vk::image_format("r32ui")]] RWTexture3D<uint> RavenVoxelBlocks3;

// Colour in the low three bytes, the count of surfaces in the top one.
uint RavenPackVoxel(float3 color, uint count)
{
	const uint3 bytes = uint3(saturate(color) * 255.0 + 0.5);
	return bytes.r | (bytes.g << 8) | (bytes.b << 16) | (count << 24);
}

// Colour, and coverage in alpha: 1 where any surface was written.
float4 RavenUnpackVoxel(uint packed)
{
	return float4(float3(packed & 0xff, (packed >> 8) & 0xff, (packed >> 16) & 0xff) / 255.0, packed != 0 ? 1.0 : 0.0);
}

// The shared-exponent format of VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: 9 bits of mantissa a channel and 5 of exponent, so
// the largest value is 65408. Zero stays zero, so an empty voxel emits nothing.
uint RavenPackRgb9e5(float3 color)
{
	const float3 clamped = clamp(color, 0.0, 65408.0);
	const float largest = max(max(clamped.r, clamped.g), clamped.b);
	if (largest < 1.0 / 32768.0)
		return 0;
	int exponent = max(-16, int(floor(log2(largest)))) + 16;
	float scale = exp2(float(exponent - 15 - 9));
	if (floor(largest / scale + 0.5) == 512.0)
	{
		scale *= 2.0;
		++exponent;
	}
	const uint3 mantissa = uint3(floor(clamped / scale + 0.5));
	return mantissa.r | (mantissa.g << 9) | (mantissa.b << 18) | (uint(exponent) << 27);
}

float3 RavenUnpackRgb9e5(uint packed)
{
	const float scale = exp2(float(int(packed >> 27) - 15 - 9));
	return float3(packed & 0x1ff, (packed >> 9) & 0x1ff, (packed >> 18) & 0x1ff) * scale;
}

// The texel of a world cell: its cell modulo the resolution, a power of two, for negative cells too.
int3 RavenVoxelTexel(int3 cell)
{
	return cell & (RAVEN_VOXEL_RESOLUTION - 1);
}

// The world cell of a level's lowest corner, which is a whole number of voxels from the origin.
int3 RavenVoxelBase(float4 level)
{
	return int3(round(level.xyz / level.w));
}

uint RavenLoadVoxelWord(uint level, int3 worldCell)
{
	const int3 cell = RavenVoxelTexel(worldCell);
	switch (level)
	{
	case 0: return RavenVoxelAlbedo0[cell];
	case 1: return RavenVoxelAlbedo1[cell];
	case 2: return RavenVoxelAlbedo2[cell];
	default: return RavenVoxelAlbedo3[cell];
	}
}

// The block word of a world cell's block (G7): non-zero where any voxel in the block is covered. Blocks wrap as voxels
// do; the shift rounds negative cells down.
uint RavenLoadVoxelBlock(uint level, int3 worldCell)
{
	const int3 block = (worldCell >> RAVEN_VOXEL_BLOCK_SHIFT) & (RAVEN_VOXEL_RESOLUTION / RAVEN_VOXEL_BLOCK - 1);
	switch (level)
	{
	case 0: return RavenVoxelBlocks0[block];
	case 1: return RavenVoxelBlocks1[block];
	case 2: return RavenVoxelBlocks2[block];
	default: return RavenVoxelBlocks3[block];
	}
}
// Marks a world cell's block covered. Writes from different draws must be atomic to be ordered without a barrier, so
// only the surface that first covers a voxel marks its block.
void RavenMarkVoxelBlock(uint level, int3 worldCell)
{
	const int3 block = (worldCell >> RAVEN_VOXEL_BLOCK_SHIFT) & (RAVEN_VOXEL_RESOLUTION / RAVEN_VOXEL_BLOCK - 1);
	switch (level)
	{
	case 0: InterlockedOr(RavenVoxelBlocks0[block], 1u); break;
	case 1: InterlockedOr(RavenVoxelBlocks1[block], 1u); break;
	case 2: InterlockedOr(RavenVoxelBlocks2[block], 1u); break;
	default: InterlockedOr(RavenVoxelBlocks3[block], 1u); break;
	}
}
// A voxel's colour, and its coverage in alpha.
float4 RavenLoadVoxel(uint level, int3 cell)
{
	return RavenUnpackVoxel(RavenLoadVoxelWord(level, cell));
}

// A voxel's emitted light.
float3 RavenLoadVoxelEmission(uint level, int3 worldCell)
{
	const int3 cell = RavenVoxelTexel(worldCell);
	switch (level)
	{
	case 0: return RavenUnpackRgb9e5(RavenVoxelEmission0[cell]);
	case 1: return RavenUnpackRgb9e5(RavenVoxelEmission1[cell]);
	case 2: return RavenUnpackRgb9e5(RavenVoxelEmission2[cell]);
	default: return RavenUnpackRgb9e5(RavenVoxelEmission3[cell]);
	}
}

// One compare-and-swap of a voxel's colour word; original is what the voxel held.
void RavenSwapVoxel(uint level, int3 cell, uint expected, uint value, out uint original)
{
	switch (level)
	{
	case 0: InterlockedCompareExchange(RavenVoxelAlbedo0[cell], expected, value, original); break;
	case 1: InterlockedCompareExchange(RavenVoxelAlbedo1[cell], expected, value, original); break;
	case 2: InterlockedCompareExchange(RavenVoxelAlbedo2[cell], expected, value, original); break;
	default: InterlockedCompareExchange(RavenVoxelAlbedo3[cell], expected, value, original); break;
	}
}

// Adds a surface to a voxel: its colour into the running mean, its emitted light if brighter. Each try swaps in the
// mean with what the voxel held; a try loses only to another surface's write, and a bounded number keep a crowded
// voxel from stalling the draw.
void RavenStoreVoxel(uint level, int3 worldCell, float3 color, float3 emission)
{
	const int3 cell = RavenVoxelTexel(worldCell);
	uint expected = 0;
	uint value = RavenPackVoxel(color, 1);
	for (uint attempt = 0; attempt < 16; ++attempt)
	{
		uint original;
		RavenSwapVoxel(level, cell, expected, value, original);
		if (original == expected)
		{
			// The voxel's first surface marks its block.
			if (original == 0u)
				RavenMarkVoxelBlock(level, worldCell);
			break;
		}
		const uint count = original >> 24;
		if (count >= 255)
			break;
		expected = original;
		const float3 mean = (RavenUnpackVoxel(original).rgb * count + color) / (count + 1);
		value = RavenPackVoxel(mean, count + 1);
	}
	const uint light = RavenPackRgb9e5(emission);
	if (light == 0)
		return;
	switch (level)
	{
	case 0: InterlockedMax(RavenVoxelEmission0[cell], light); break;
	case 1: InterlockedMax(RavenVoxelEmission1[cell], light); break;
	case 2: InterlockedMax(RavenVoxelEmission2[cell], light); break;
	default: InterlockedMax(RavenVoxelEmission3[cell], light); break;
	}
}

// Where a ray meets the voxel copy (RavenTraceVoxels).
struct RavenVoxelHit
{
	bool Hit;
	// The ray started inside a covered voxel (GI-G step 1), and Distance is 0.
	bool Inside;
	// Metres along the ray; the trace's limit where it hit nothing.
	float Distance;
	uint Level;
	// The world cell (RavenLoadVoxel).
	int3 Cell;
	// The face the ray entered through, or against the ray where it started inside a covered voxel or a voxel just past
	// a finer level, which no face is known for.
	float3 Normal;
};

// Walks a ray through the copy up to limit metres, in order along it: at each point through the finest filled level
// there, until it leaves that level or enters a finer one. levels are each level's lowest corner and voxel size in W
// (the frame's VoxelLevels), W 0 for a level not filled. A coarser voxel whose centre lies inside the next finer level
// counts as empty, since that level walks what it holds: otherwise the coarse voxels
// around a finer level's edge would stop rays its empty voxels let through.
//
// With spread above 0 the ray is a cone of that many metres across per metre along it (G5b): from where a level's
// voxels are smaller than the cone, the ray walks the next coarser level instead, which also walks what the finer one
// holds there. A glossy reflection needs no finer detail, and a long ray takes a few coarse steps instead of many fine.
//
// own is the plane of the surface the ray left (its normal, and the plane's distance along it) and ownSize the voxel
// size its start cleared. Where the ray enters a level with larger voxels near its start, the ones that plane passes
// through count as empty: they hold the surface itself, which would show as a dark line along the level's edge.
//
// A ray that starts inside a covered voxel hits at once and is marked Inside, as a ray traced against triangles meets a
// back face (GI-G step 1). Which side of the covered voxels is open the copy cannot tell: it holds surfaces, not solids.
RavenVoxelHit RavenTraceVoxelCone(float3 origin, float3 direction, float limit, float4 levels[RAVEN_VOXEL_LEVELS],
	float spread, float4 own, float ownSize)
{
	// Half a voxel's reach along the normal, in voxels, and a little for a surface on a voxel's face.
	const float ownReach = 0.5 * dot(abs(own.xyz), float3(1.0, 1.0, 1.0)) + 0.05;
	RavenVoxelHit result;
	result.Hit = false;
	result.Inside = false;
	result.Distance = limit;
	result.Level = 0;
	result.Cell = int3(0, 0, 0);
	result.Normal = -direction;
	// Axes the ray does not move along never reach their next boundary: a tiny component keeps its sign, so the step
	// and the boundary ahead agree.
	float3 inverse;
	[unroll] for (uint component = 0; component < 3; ++component)
		inverse[component] = 1.0 / (abs(direction[component]) > 1.0e-6 ? direction[component] :
			(direction[component] < 0.0 ? -1.0e-6 : 1.0e-6));
	const int3 step = int3(direction.x < 0.0 ? -1 : 1, direction.y < 0.0 ? -1 : 1, direction.z < 0.0 ? -1 : 1);
	const float extent = float(RAVEN_VOXEL_RESOLUTION);
	float t = 0.0;
	for (uint segment = 0; segment < 3 * RAVEN_VOXEL_LEVELS + 1 && t < limit; ++segment)
	{
		// The finest level holding the point at t whose voxels the cone fits; and where the ray next enters a finer one,
		// which ends the walk.
		int chosen = -1;
		float2 span = float2(0.0, 0.0);
		uint entryAxis = 3u;
		float end = limit;
		uint first = 0;
		while (first + 1 < RAVEN_VOXEL_LEVELS && spread > 0.0 && levels[first].w <= t * spread)
			++first;
		for (uint level = first; level < RAVEN_VOXEL_LEVELS; ++level)
		{
			const float size = levels[level].w;
			if (size <= 0.0)
				continue;
			uint axis;
			const float2 levelSpan = RavenRaySlabs(origin, inverse, levels[level].xyz, levels[level].xyz + size * extent, axis);
			if (levelSpan.x >= levelSpan.y || levelSpan.y <= t)
				continue;
			if (chosen < 0 && levelSpan.x <= t)
			{
				chosen = int(level);
				span = levelSpan;
				entryAxis = levelSpan.x == t ? axis : 3u;
			}
			else if (chosen < 0)
				end = min(end, levelSpan.x);
		}
		if (chosen < 0)
		{
			// Outside every level: on to the nearest one ahead, if any.
			if (end >= limit)
				break;
			t = end;
			continue;
		}
		end = min(end, span.y);
		const uint level = uint(chosen);
		const float size = levels[level].w;
		// Where the cone outgrows the level's voxels, the next level takes over.
		if (spread > 0.0 && level + 1 < RAVEN_VOXEL_LEVELS)
			end = min(end, max(size / spread, t));
		const float3 corner = levels[level].xyz;
		const int3 base = RavenVoxelBase(levels[level]);
		// The next finer level, whose voxels this level's do not repeat, where the ray walks it.
		const bool skipFiner = level > first && levels[level - 1].w > 0.0;
		const float3 finerLow = skipFiner ? levels[level - 1].xyz : float3(0.0, 0.0, 0.0);
		const float3 finerHigh = skipFiner ? finerLow + levels[level - 1].w * extent : float3(0.0, 0.0, 0.0);
		const float3 start = (origin + direction * t - corner) / size;
		int3 cell = clamp(int3(floor(start)), 0, RAVEN_VOXEL_RESOLUTION - 1);
		const float3 delta = abs(inverse) * size;
		const float segmentStart = t;
		float3 next = t + ((float3(cell) + float3(step > 0) - start) * size) * inverse;
		uint axis = entryAxis;
		for (uint walk = 0; walk < 3 * RAVEN_VOXEL_RESOLUTION; ++walk)
		{
			// An empty block (G7) is crossed in one step, to the cell the ray enters past the face it leaves by; on the
			// other axes the cell stays inside the block it left, which the ray has not crossed there.
			if (RavenLoadVoxelBlock(level, base + cell) == 0u)
			{
				const int3 low = cell & ~(RAVEN_VOXEL_BLOCK - 1);
				const float3 bound = float3(low) + float3(step > 0) * float(RAVEN_VOXEL_BLOCK);
				const float3 leave = segmentStart + ((bound - start) * size) * inverse;
				axis = leave.x < leave.y ? (leave.x < leave.z ? 0u : 2u) : (leave.y < leave.z ? 1u : 2u);
				t = leave[axis];
				if (t >= end)
					break;
				const float3 at = start + direction * ((t - segmentStart) / size);
				cell = clamp(int3(floor(at)), low, low + (RAVEN_VOXEL_BLOCK - 1));
				cell[axis] = step[axis] > 0 ? low[axis] + RAVEN_VOXEL_BLOCK : low[axis] - 1;
				if (cell[axis] < 0 || cell[axis] >= RAVEN_VOXEL_RESOLUTION)
					break;
				next = segmentStart + ((float3(cell) + float3(step > 0) - start) * size) * inverse;
				continue;
			}
			const float3 centre = corner + (float3(cell) + 0.5) * size;
			const bool repeated = skipFiner && all(centre > finerLow) && all(centre < finerHigh);
			const bool leaving = size > ownSize && t < 4.0 * size && abs(dot(own.xyz, centre) - own.w) < ownReach * size;
			if (!repeated && !leaving && RavenLoadVoxelWord(level, base + cell) != 0)
			{
				result.Hit = true;
				result.Distance = t;
				result.Level = level;
				result.Cell = base + cell;
				if (axis < 3u)
				{
					result.Normal = float3(0.0, 0.0, 0.0);
					result.Normal[axis] = -float(step[axis]);
				}
				// No face crossed and no distance gone: the start's own voxel is covered.
				result.Inside = axis == 3u && t <= 0.0;
				return result;
			}
			axis = next.x < next.y ? (next.x < next.z ? 0u : 2u) : (next.y < next.z ? 1u : 2u);
			t = next[axis];
			if (t >= end)
				break;
			cell[axis] += step[axis];
			next[axis] += delta[axis];
			// Rounding can put the level's exit a hair past its last boundary.
			if (cell[axis] < 0 || cell[axis] >= RAVEN_VOXEL_RESOLUTION)
				break;
		}
		t = end;
	}
	return result;
}

// A ray of no width (RavenTraceVoxelCone).
RavenVoxelHit RavenTraceVoxels(float3 origin, float3 direction, float limit, float4 levels[RAVEN_VOXEL_LEVELS])
{
	// No surface to leave: no voxel is larger than its start cleared.
	return RavenTraceVoxelCone(origin, direction, limit, levels, 0.0, 0.0, 1.0e9);
}

// What Voxelize.vert.hlsl writes and Voxelize.frag.hlsl reads: the lit stage's colour, UV, texture and material
// locations, then the position in the level's voxels, the level, and the box of the level's cells this fill writes
// (low and high corners, 8 bits an axis) with the level's lowest corner's world cell.
struct RavenVoxelizeVarying
{
	[[vk::location(0)]] float3 Color : COLOR0;
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(6)]] nointerpolation uint Texture : TEXCOORD3;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
	[[vk::location(10)]] float3 Voxel : TEXCOORD7;
	[[vk::location(11)]] nointerpolation uint Level : TEXCOORD8;
	[[vk::location(12)]] nointerpolation uint2 Region : TEXCOORD9;
	[[vk::location(13)]] nointerpolation int3 Base : TEXCOORD10;
};

// A cell box packed 8 bits an axis (VulkanVoxels::VoxelizeConstants::Region).
int3 RavenUnpackVoxelCells(uint packed)
{
	return int3(packed & 0xff, (packed >> 8) & 0xff, (packed >> 16) & 0xff);
}

#endif
