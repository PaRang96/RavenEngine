// Ambient occlusion's blur (docs/VisualQualityDesign.md, V7, T10): an average of the traced reduced-resolution
// visibility over a window as wide as the trace's noise tile (RAVEN_AMBIENT_TILE), which holds each of its offsets once,
// so a smooth surface's noise cancels. Each texel is weighed by how close its depth lies to the plane through the
// centre, so occlusion does not bleed across edges between near and far surfaces, while a slope seen at a grazing
// angle keeps its whole window. It keeps the depth beside the result for the shading's upsampling.
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

struct BlurConstants
{
	uint Input;
	uint Width;
	uint Height;
	uint Padding;
};
[[vk::push_constant]] BlurConstants Blur;

// Texels on each side of the centre.
static const int Reach = RAVEN_AMBIENT_TILE / 2;
static const int Width = 2 * Reach + 1;
// The relative depth difference from the centre's plane at which a neighbour's weight has fallen to about a third.
static const float DepthTolerance = 0.05;

// The change of inverse depth from the centre to one texel along an axis: the side whose change is smaller, so a
// centre beside an edge keeps its own surface's slope. Inverse depth is linear across a plane on a perspective
// camera's screen; an orthographic camera's departs from a line only by the square of the window's small change. A
// centre whose two sides both leave its surface the opposite ways, a ridge or gap one texel wide such as a spear or
// a far unit's leg, has no slope of its own: 0 weighs it by depth alone, or the plane through the edge would take in
// the surface beyond it whole.
float InverseSlope(float before, float centre, float after, float tolerance)
{
	const float back = centre - before;
	const float ahead = after - centre;
	const float smaller = abs(back) < abs(ahead) ? back : ahead;
	return abs(smaller) <= tolerance || back * ahead > 0.0 ? smaller : 0.0;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= Blur.Width || id.y >= Blur.Height)
		return;
	const float depth = RavenTextures[Blur.Input].Load(int3(id.xy, 0)).y;
	// x the visibility, y one over the view depth.
	float2 window[Width][Width];
	[unroll]
	for (int y = 0; y < Width; ++y)
	{
		[unroll]
		for (int x = 0; x < Width; ++x)
		{
			const int2 texel = clamp(int2(id.xy) + int2(x - Reach, y - Reach), int2(0, 0),
				int2(Blur.Width - 1, Blur.Height - 1));
			const float2 value = RavenTextures[Blur.Input].Load(int3(texel, 0)).xy;
			window[y][x] = float2(value.x, 1.0 / max(value.y, 1.0e-6));
		}
	}
	const float centre = window[Reach][Reach].y;
	const float tolerance = DepthTolerance * centre;
	const float slopeX = InverseSlope(window[Reach][Reach - 1].y, centre, window[Reach][Reach + 1].y, tolerance);
	const float slopeY = InverseSlope(window[Reach - 1][Reach].y, centre, window[Reach + 1][Reach].y, tolerance);
	float sum = 0.0;
	float weights = 0.0;
	[unroll]
	for (int y = 0; y < Width; ++y)
	{
		[unroll]
		for (int x = 0; x < Width; ++x)
		{
			const float expected = centre + slopeX * float(x - Reach) + slopeY * float(y - Reach);
			const float weight = exp(-abs(window[y][x].y - expected) / tolerance);
			sum += window[y][x].x * weight;
			weights += weight;
		}
	}
	Output[id.xy] = float4(sum / max(weights, 1.0e-6), depth, 0.0, 0.0);
}
