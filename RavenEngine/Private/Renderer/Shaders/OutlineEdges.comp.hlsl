// The outline's edges (docs/VisualQualityDesign.md, V8; trimmed in V10): for each pixel, the outline line over it, as
// display color and coverage. The nearest outlined pixel within the widest outline is an exact Euclidean distance in
// two steps, the nearest along each row and then the nearest of those along each column. Each group works on one
// tile of RAVEN_OUTLINE_TILE pixels square: it loads the tile and a border of the widest outline into group-shared
// memory once, runs both steps there, and writes the tile's lines. A tile with no outlined pixel in reach writes
// only its entry in the tile image (0), and the output pass reads no line there.
//
// A pixel covers an outline as far out as the outline's width, fading over the pixel beyond, and an outlined pixel
// has none: the line runs around objects, not over them.
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
// RGB: the line's display color (sRGB); A: its coverage.
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> Edges;
// One texel per tile: R is 1 where the tile wrote lines, 0 where it has none.
[[vk::binding(1, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> Tiles;

struct OutlineEdgesConstants
{
	// The outline image's bindless element: color, and the width as a share of the widest (0 for none).
	uint Input;
	uint Width;
	uint Height;
	uint Padding;
	// The outline image's size; Width and Height are the lines image's.
	uint InputWidth;
	uint InputHeight;
};
[[vk::push_constant]] OutlineEdgesConstants Outline;

#define OUTLINE_REACH RAVEN_OUTLINE_MAX_WIDTH
// The tile and its border on each side.
#define OUTLINE_SPAN (RAVEN_OUTLINE_TILE + 2 * OUTLINE_REACH)
#define OUTLINE_THREADS (RAVEN_OUTLINE_TILE * RAVEN_OUTLINE_TILE)
// The row step's code for "no outlined pixel in reach": above every distance and width code.
#define OUTLINE_NONE 255u

// The outline image's texels over the tile and its border, as RGBA bytes; 0 where nothing is outlined.
groupshared uint Texels[OUTLINE_SPAN * OUTLINE_SPAN];
// For each row of the span and each column of the tile: the nearest outlined texel along the row, as its RGB bytes and,
// in the top byte, its distance and its outline's width less one (distance * RAVEN_OUTLINE_MAX_WIDTH + width - 1), or
// OUTLINE_NONE.
groupshared uint Nearest[OUTLINE_SPAN * RAVEN_OUTLINE_TILE];
groupshared uint Covered;

uint PackBytes(float4 value)
{
	const uint4 bytes = uint4(round(saturate(value) * 255.0));
	return bytes.r | bytes.g << 8 | bytes.b << 16 | bytes.a << 24;
}

[numthreads(RAVEN_OUTLINE_TILE, RAVEN_OUTLINE_TILE, 1)]
void CSMain(uint3 tile : SV_GroupID, uint3 local : SV_GroupThreadID, uint index : SV_GroupIndex)
{
	if (index == 0)
		Covered = 0;
	GroupMemoryBarrierWithGroupSync();

	// Load the span once; texels outside the image are not outlined.
	const int2 origin = int2(tile.xy) * RAVEN_OUTLINE_TILE - OUTLINE_REACH;
	uint any = 0;
	for (uint texel = index; texel < OUTLINE_SPAN * OUTLINE_SPAN; texel += OUTLINE_THREADS)
	{
		const int2 position = origin + int2(texel % OUTLINE_SPAN, texel / OUTLINE_SPAN);
		uint bytes = 0;
		if (all(position >= 0) && position.x < int(Outline.Width) && position.y < int(Outline.Height))
		{
			// The input texel under this pixel's center, in integers so that equal sizes give the pixel itself.
			const uint2 input = (2u * uint2(position) + 1u) * uint2(Outline.InputWidth, Outline.InputHeight) /
				(2u * uint2(Outline.Width, Outline.Height));
			const float4 value = RavenTextures[Outline.Input].Load(int3(input, 0));
			if (value.a > 0.0)
				bytes = PackBytes(value);
		}
		Texels[texel] = bytes;
		any |= bytes;
	}
	if (any != 0)
		InterlockedOr(Covered, 1u);
	GroupMemoryBarrierWithGroupSync();
	if (Covered == 0)
	{
		if (index == 0)
			Tiles[tile.xy] = 0.0;
		return;
	}

	// Along the rows: for each row of the span, the nearest outlined texel to each of the tile's columns.
	for (uint entry = index; entry < OUTLINE_SPAN * RAVEN_OUTLINE_TILE; entry += OUTLINE_THREADS)
	{
		const uint row = entry / RAVEN_OUTLINE_TILE;
		const int center = int(entry % RAVEN_OUTLINE_TILE) + OUTLINE_REACH;
		int nearest = OUTLINE_REACH + 1;
		uint found = 0;
		for (int offset = -OUTLINE_REACH; offset <= OUTLINE_REACH; ++offset)
		{
			if (abs(offset) >= nearest)
				continue;
			const uint bytes = Texels[row * OUTLINE_SPAN + uint(center + offset)];
			if (bytes != 0)
			{
				nearest = abs(offset);
				found = bytes;
			}
		}
		uint code = OUTLINE_NONE;
		if (nearest <= OUTLINE_REACH)
		{
			const float share = float(found >> 24) / 255.0;
			const uint widthLess = uint(clamp(round(share * RAVEN_OUTLINE_MAX_WIDTH), 1.0, float(RAVEN_OUTLINE_MAX_WIDTH))) - 1u;
			code = uint(nearest) * RAVEN_OUTLINE_MAX_WIDTH + widthLess;
		}
		Nearest[entry] = (found & 0x00FFFFFFu) | code << 24;
	}
	GroupMemoryBarrierWithGroupSync();

	// Along the columns: the nearest of the rows' nearest is the nearest in the plane.
	const int2 pixel = int2(tile.xy) * RAVEN_OUTLINE_TILE + int2(local.xy);
	if (index == 0)
		Tiles[tile.xy] = 1.0;
	if (pixel.x >= int(Outline.Width) || pixel.y >= int(Outline.Height))
		return;
	float4 result = 0.0;
	for (int offset = -OUTLINE_REACH; offset <= OUTLINE_REACH; ++offset)
	{
		const uint nearest = Nearest[uint(int(local.y) + OUTLINE_REACH + offset) * RAVEN_OUTLINE_TILE + local.x];
		const uint code = nearest >> 24;
		if (code >= RAVEN_OUTLINE_MAX_WIDTH * (RAVEN_OUTLINE_MAX_WIDTH + 1))
			continue;
		const float across = float(code / RAVEN_OUTLINE_MAX_WIDTH);
		// An outlined pixel has no line.
		if (offset == 0 && across == 0.0)
		{
			result = 0.0;
			break;
		}
		const float reach = float(code % RAVEN_OUTLINE_MAX_WIDTH + 1u);
		const float coverage = saturate(reach + 1.0 - sqrt(across * across + float(offset * offset)));
		if (coverage > result.a)
			result = float4(float3(nearest & 0xFFu, (nearest >> 8) & 0xFFu, (nearest >> 16) & 0xFFu) / 255.0, coverage);
	}
	Edges[pixel] = result;
}
