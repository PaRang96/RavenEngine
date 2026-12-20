// Small values and conversions several engine programs share (docs/CodingRules.md, rule 1).
#ifndef RAVEN_COMMON_HLSLI
#define RAVEN_COMMON_HLSLI

// Rec. 709 luminance weights of linear color, the primaries every Raven image uses.
static const float3 RavenLuminanceWeights = float3(0.2126, 0.7152, 0.0722);

float RavenLuminance(float3 color)
{
	return dot(color, RavenLuminanceWeights);
}

// The motion a surface writes to leave its motion to the camera's reprojection (docs/VisualQualityDesign.md, V-C):
// half precision's largest value, which no real motion reaches. The scene pass clears motion to it.
static const float2 RavenCameraMotion = float2(65504.0, 65504.0);

bool RavenIsCameraMotion(float2 motion)
{
	return motion.x > 60000.0;
}

// The sRGB transfer function and its inverse, for targets whose format stores values as written.
float3 RavenEncodeSrgb(float3 value)
{
	const float3 low = value * 12.92;
	const float3 high = 1.055 * pow(value, 1.0 / 2.4) - 0.055;
	return select(value <= 0.0031308, low, high);
}

float3 RavenDecodeSrgb(float3 value)
{
	const float3 low = value / 12.92;
	const float3 high = pow((value + 0.055) / 1.055, 2.4);
	return select(value <= 0.04045, low, high);
}

// Where a ray enters and leaves a box, as distances along it; axis is the one whose slab it enters last.
float2 RavenRaySlabs(float3 origin, float3 inverse, float3 low, float3 high, out uint axis)
{
	const float3 a = (low - origin) * inverse;
	const float3 b = (high - origin) * inverse;
	const float3 entry = min(a, b);
	const float3 exit = max(a, b);
	axis = entry.x > entry.y ? (entry.x > entry.z ? 0u : 2u) : (entry.y > entry.z ? 1u : 2u);
	return float2(max(max(entry.x, entry.y), entry.z), min(min(exit.x, exit.y), exit.z));
}

#endif
