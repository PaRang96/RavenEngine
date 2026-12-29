// Ambient occlusion (docs/VisualQualityDesign.md, V7, T10): ground-truth ambient occlusion (Jimenez et al. 2016,
// "Practical Realtime Strategies for Accurate Indirect Occlusion", in the form of Intel's XeGTAO). For each texel
// of the reduced image (half resolution at high quality, a quarter at low, V10) it reconstructs the surface from the
// depth prepass, finds the highest horizon on either side along a few screen-space slices, and integrates the
// cosine-weighted visible arc around the surface normal. The slice angle and step offsets turn every frame, so
// temporal anti-aliasing averages the noise; the blur pass that follows removes most of it without temporal
// anti-aliasing.
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

struct TraceConstants
{
	uint Depth;
	uint Width;
	uint Height;
	uint Frame;
	// The projection's (0, 0), (1, 1), (2, 2) and (2, 3).
	float4 Projection;
	// X the world radius in metres, Y 1 for a perspective camera, Z and W the output's size.
	float4 Settings;
};
[[vk::push_constant]] TraceConstants Ao;

static const float Pi = 3.14159265;
// Slices per texel and steps along each side of a slice: 2 x 2 x 4 = 16 depth reads, XeGTAO's high preset.
static const uint Slices = 2;
static const uint Steps = 4;
// The share of the radius over which an occluder's weight fades to nothing, so the effect has no hard edge.
static const float FalloffShare = 0.615;
// Raises the visible share: XeGTAO's default, which matches reference renders of the cosine-weighted integral.
static const float FinalPower = 2.2;
// The fewest pixels a slice may span; nearer sampling only reads the texel's own neighbours.
static const float MinRadiusPixels = 2.0;
// The most pixels a slice may span at 1440p, so very near surfaces do not read the whole screen.
static const float MaxRadiusPixels = 256.0;

// Metres in front of the camera at a reverse-Z depth; far for the cleared far plane.
float ViewDepth(float raw)
{
	const bool perspective = Ao.Settings.y != 0.0;
	return perspective ? Ao.Projection.w / max(raw + Ao.Projection.z, 1.0e-7) : (Ao.Projection.w - raw) / Ao.Projection.z;
}

// The view-space position (y up, looking down -z) of the full-resolution pixel centre at pixel.
float3 ViewPosition(float2 pixel)
{
	const int2 texel = clamp(int2(pixel), int2(0, 0), int2(Ao.Width - 1, Ao.Height - 1));
	const float raw = RavenTextures[Ao.Depth].Load(int3(texel, 0)).r;
	const float depth = ViewDepth(raw);
	const float2 ndc = (float2(texel) + 0.5) / float2(Ao.Width, Ao.Height) * 2.0 - 1.0;
	const float scale = Ao.Settings.y != 0.0 ? depth : 1.0;
	return float3(ndc.x * scale / Ao.Projection.x, ndc.y * scale / Ao.Projection.y, -depth);
}

// Interleaved gradient noise (Jimenez 2014): well spread across neighbouring pixels.
float Noise(float2 pixel)
{
	return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

float FastAcos(float x)
{
	const float r = sqrt(1.0 - saturate(abs(x))) * (1.5707963 - 0.1565827 * abs(x));
	return x >= 0.0 ? r : Pi - r;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint2 size = uint2(Ao.Settings.zw);
	if (id.x >= size.x || id.y >= size.y)
		return;
	// The texel stands for the top-left pixel of its block: 2 x 2 at half resolution, 4 x 4 at a quarter (V10).
	const uint block = (Ao.Width + size.x - 1u) / size.x;
	const float2 pixel = float2(id.xy * block) + 0.5;
	const float raw = RavenTextures[Ao.Depth].Load(int3(int2(pixel), 0)).r;
	const float3 position = ViewPosition(pixel);
	const float depth = -position.z;
	if (raw <= 0.0)
	{
		// The sky: nothing to occlude.
		Output[id.xy] = float4(1.0, 1.0e4, 0.0, 0.0);
		return;
	}

	// The normal from the depth: along each axis, the neighbour whose depth differs less, so edges keep their
	// own surface's slope.
	const float3 left = ViewPosition(pixel - float2(1.0, 0.0)) - position;
	const float3 right = ViewPosition(pixel + float2(1.0, 0.0)) - position;
	const float3 up = ViewPosition(pixel - float2(0.0, 1.0)) - position;
	const float3 down = ViewPosition(pixel + float2(0.0, 1.0)) - position;
	const float3 dx = abs(left.z) < abs(right.z) ? -left : right;
	const float3 dy = abs(up.z) < abs(down.z) ? -up : down;
	float3 normal = normalize(cross(dy, dx));
	// An orthographic camera's rays are parallel.
	const float3 viewDirection = Ao.Settings.y != 0.0 ? normalize(-position) : float3(0.0, 0.0, 1.0);
	if (dot(normal, viewDirection) < 0.0)
		normal = -normal;

	const float radius = Ao.Settings.x;
	const float pixelsPerMetre = 0.5 * float(Ao.Width) * abs(Ao.Projection.x) / (Ao.Settings.y != 0.0 ? depth : 1.0);
	const float radiusPixels = min(radius * pixelsPerMetre, MaxRadiusPixels);
	if (radiusPixels < MinRadiusPixels)
	{
		Output[id.xy] = float4(1.0, depth, 0.0, 0.0);
		return;
	}
	const float falloffRange = FalloffShare * radius;
	const float falloffMul = -1.0 / falloffRange;
	const float falloffAdd = (radius - falloffRange) / falloffRange + 1.0;

	// The noise turns with the frame, by the golden ratio, so successive frames sample other angles.
	const float frameTurn = float(Ao.Frame % 64u) * 0.61803399;
	const float sliceNoise = frac(Noise(float2(id.xy)) + frameTurn);
	const float stepNoise = frac(Noise(float2(id.yx) + 17.0) + frameTurn);

	float visibility = 0.0;
	[unroll]
	for (uint slice = 0; slice < Slices; ++slice)
	{
		const float angle = (float(slice) + sliceNoise) * Pi / float(Slices);
		// Screen pixels have y down; view space has y up.
		const float2 screenDirection = float2(cos(angle), sin(angle));
		const float3 direction = float3(screenDirection.x, -screenDirection.y, 0.0);
		const float3 orthogonal = direction - dot(direction, viewDirection) * viewDirection;
		const float3 axis = normalize(cross(orthogonal, viewDirection));
		const float3 projected = normal - axis * dot(normal, axis);
		const float projectedLength = length(projected);
		const float sign = dot(orthogonal, projected) >= 0.0 ? 1.0 : -1.0;
		const float cosNormal = saturate(dot(projected, viewDirection) / max(projectedLength, 1.0e-6));
		const float normalAngle = sign * FastAcos(cosNormal);
		const float lowCos0 = cos(normalAngle + Pi * 0.5);
		const float lowCos1 = cos(normalAngle - Pi * 0.5);
		float horizonCos0 = lowCos0;
		float horizonCos1 = lowCos1;
		[unroll]
		for (uint step = 0; step < Steps; ++step)
		{
			// Steps crowd near the centre, where occluders matter most.
			const float t = (float(step) + stepNoise) / float(Steps);
			const float2 offset = screenDirection * max(t * t * radiusPixels, float(step) + 1.0);
			const float3 sample0 = ViewPosition(pixel + offset) - position;
			const float3 sample1 = ViewPosition(pixel - offset) - position;
			const float length0 = length(sample0);
			const float length1 = length(sample1);
			const float weight0 = saturate(length0 * falloffMul + falloffAdd);
			const float weight1 = saturate(length1 * falloffMul + falloffAdd);
			horizonCos0 = max(horizonCos0, lerp(lowCos0, dot(sample0 / max(length0, 1.0e-6), viewDirection), weight0));
			horizonCos1 = max(horizonCos1, lerp(lowCos1, dot(sample1 / max(length1, 1.0e-6), viewDirection), weight1));
		}
		// The horizons as angles from the view direction, kept within a quarter turn of the normal.
		float h0 = -FastAcos(horizonCos1);
		float h1 = FastAcos(horizonCos0);
		h0 = normalAngle + clamp(h0 - normalAngle, -Pi * 0.5, Pi * 0.5);
		h1 = normalAngle + clamp(h1 - normalAngle, -Pi * 0.5, Pi * 0.5);
		const float sinNormal = sin(normalAngle);
		const float arc0 = (cosNormal + 2.0 * h0 * sinNormal - cos(2.0 * h0 - normalAngle)) * 0.25;
		const float arc1 = (cosNormal + 2.0 * h1 * sinNormal - cos(2.0 * h1 - normalAngle)) * 0.25;
		visibility += projectedLength * (arc0 + arc1);
	}
	visibility = pow(saturate(visibility / float(Slices)), FinalPower);
	Output[id.xy] = float4(visibility, depth, 0.0, 0.0);
}
