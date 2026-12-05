// Temporal anti-aliasing (docs/VisualQualityDesign.md, V-C): each frame the camera moves by a sub-pixel
// jitter, and this pass blends the frame into the history of earlier ones, so every pixel averages many
// positions inside it. The history is fetched where the surface was last frame, along its motion, and
// clipped to the colors around the pixel now, so what moved or appeared does not leave a ghost.
#include "Raven/Bindless.hlsli"
#include "Raven/Common.hlsli"

struct TemporalConstants
{
	// From this frame's clip space without jitter to the previous frame's: follows the camera for surfaces
	// that leave their motion to it.
	float4 Reprojection[4];
	uint Color;
	uint Motion;
	uint Depth;
	uint History;
	// Nonzero when there is no history yet, after a new renderer or a cut.
	uint Reset;
	uint Width;
	uint Height;
	// How much of the result comes from the history, such as 0.9.
	float Feedback;
	// This frame's jitter in clip space.
	float2 Jitter;
	float2 Padding;
};
[[vk::push_constant]] TemporalConstants Constants;

float3 ToYCoCg(float3 c)
{
	return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 FromYCoCg(float3 c)
{
	return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float3 LoadColor(int2 texel)
{
	return max(RavenTextures[Constants.Color].Load(int3(texel, 0)).rgb, 0.0);
}

// The history between texels, with a Catmull-Rom filter from nine bilinear fetches (Jimenez and Sousa), so
// it stays sharp as it is resampled every frame.
float3 SampleHistory(float2 uv, float2 size)
{
	const float2 position = uv * size;
	const float2 center = floor(position - 0.5) + 0.5;
	const float2 f = position - center;
	const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	const float2 w3 = f * f * (-0.5 + 0.5 * f);
	const float2 w12 = w1 + w2;
	const float2 offset12 = w2 / w12;
	const float2 uv0 = (center - 1.0) / size;
	const float2 uv3 = (center + 2.0) / size;
	const float2 uv12 = (center + offset12) / size;
	Texture2D<float4> history = RavenTextures[Constants.History];
	float3 result = 0.0;
	result += history.SampleLevel(RavenSamplers[0], float2(uv0.x, uv0.y), 0).rgb * (w0.x * w0.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv12.x, uv0.y), 0).rgb * (w12.x * w0.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv3.x, uv0.y), 0).rgb * (w3.x * w0.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv0.x, uv12.y), 0).rgb * (w0.x * w12.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv12.x, uv12.y), 0).rgb * (w12.x * w12.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv3.x, uv12.y), 0).rgb * (w3.x * w12.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv0.x, uv3.y), 0).rgb * (w0.x * w3.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv12.x, uv3.y), 0).rgb * (w12.x * w3.y);
	result += history.SampleLevel(RavenSamplers[0], float2(uv3.x, uv3.y), 0).rgb * (w3.x * w3.y);
	return max(result, 0.0);
}

// Moves the history toward the box's center until it lies inside (Playdead, INSIDE).
float3 ClipToBox(float3 history, float3 low, float3 high)
{
	const float3 center = 0.5 * (high + low);
	const float3 extent = 0.5 * (high - low) + 1.0e-4;
	const float3 offset = history - center;
	const float3 units = abs(offset / extent);
	const float largest = max(units.x, max(units.y, units.z));
	return largest > 1.0 ? center + offset / largest : history;
}

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const int2 texel = int2(position.xy);
	const int2 last = int2(Constants.Width, Constants.Height) - 1;
	const float2 size = float2(Constants.Width, Constants.Height);
	const float2 uv = (float2(texel) + 0.5) / size;

	// The 3 x 3 neighbourhood: its color spread in YCoCg, and its nearest surface, whose motion carries
	// edges along with the object in front.
	float3 current = 0.0;
	float3 sum = 0.0;
	float3 squares = 0.0;
	float3 low = 1.0e9;
	float3 high = -1.0e9;
	float nearest = 0.0;
	int2 nearestTexel = texel;
	[unroll]
	for (int y = -1; y <= 1; ++y)
	{
		[unroll]
		for (int x = -1; x <= 1; ++x)
		{
			const int2 neighbour = clamp(texel + int2(x, y), int2(0, 0), last);
			const float3 color = ToYCoCg(LoadColor(neighbour));
			if (x == 0 && y == 0)
				current = color;
			sum += color;
			squares += color * color;
			low = min(low, color);
			high = max(high, color);
			// Reverse-Z: larger depth is nearer.
			const float depth = RavenTextures[Constants.Depth].Load(int3(neighbour, 0)).r;
			if (depth > nearest)
			{
				nearest = depth;
				nearestTexel = neighbour;
			}
		}
	}
	if (Constants.Reset != 0)
		return float4(FromYCoCg(current), 1.0);

	float2 motion = RavenTextures[Constants.Motion].Load(int3(nearestTexel, 0)).rg;
	if (RavenIsCameraMotion(motion))
	{
		// The camera's motion through the nearest depth, for surfaces that do not know their own.
		const float2 clip = uv * 2.0 - 1.0 - Constants.Jitter;
		const float4 previous = Constants.Reprojection[0] * clip.x + Constants.Reprojection[1] * clip.y +
			Constants.Reprojection[2] * nearest + Constants.Reprojection[3];
		motion = (clip - previous.xy / max(previous.w, 1.0e-6)) * 0.5;
	}
	const float2 historyUv = uv - motion;
	if (any(historyUv < 0.0) || any(historyUv > 1.0))
		return float4(FromYCoCg(current), 1.0);

	// Variance clipping: the box spans the neighbourhood's mean and spread, within its extremes.
	const float3 mean = sum / 9.0;
	const float3 spread = sqrt(max(squares / 9.0 - mean * mean, 0.0));
	const float3 boxLow = max(low, mean - 1.25 * spread);
	const float3 boxHigh = min(high, mean + 1.25 * spread);
	const float3 history = ClipToBox(ToYCoCg(SampleHistory(historyUv, size)), boxLow, boxHigh);

	// Weighted by inverse luminance, so a single bright sample does not flicker through the average.
	const float currentWeight = (1.0 - Constants.Feedback) / (1.0 + current.x);
	const float historyWeight = Constants.Feedback / (1.0 + history.x);
	const float3 result = (current * currentWeight + history * historyWeight) / (currentWeight + historyWeight);
	return float4(max(FromYCoCg(result), 0.0), 1.0);
}
