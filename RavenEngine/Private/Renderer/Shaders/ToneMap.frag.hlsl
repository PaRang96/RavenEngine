// The output pass (docs/VisualQualityDesign.md, T4, V5): turns the scene's exposed linear HDR image into
// display colors. In order: bloom (V8), white balance, contrast and saturation around middle grey, the camera's tone
// curve (AgX, Khronos PBR Neutral or ACES), an optional grading table on the encoded colors, outlines (V8), and sRGB
// encoding.
#include "Raven/Bindless.hlsli"
#include "Raven/Common.hlsli"
#include "Raven/Limits.hlsli"

struct ToneMapConstants
{
	// The HDR image's bindless element.
	uint Input;
	// Nonzero when the target stores the encoded value as is (UNORM), so the shader encodes sRGB.
	uint EncodeSrgb;
	// RAVEN_TONE_MAPPER_* (Raven/Limits.hlsli).
	uint Curve;
	// The grading table's bindless element, 0 for none.
	uint Table;
	// RGB: white-balance gains; W: contrast.
	float4 Balance;
	float Saturation;
	// Bloom's largest level (V8, T11), 0 for none, and the share of light it spreads.
	uint Bloom;
	float BloomStrength;
	// The outline's spreading step (V8, OutlineRows.comp.hlsl), 0 for no outlines.
	uint Outline;
};
[[vk::push_constant]] ToneMapConstants Constants;

// AgX (Troy Sobotka), the minimal fit by Benjamin Wrensch: into AgX's working space, a log encoding from
// -12.47 to +4.03 EV around middle grey, a sigmoid, and back to linear display colors.
float3 AgX(float3 color)
{
	const float3x3 inset = float3x3(
		0.842479062253094, 0.0784335999999992, 0.0792237451477643,
		0.0423282422610123, 0.878468636469772, 0.0791661274605434,
		0.0423756549057051, 0.0784336, 0.879142973793104);
	const float3x3 outset = float3x3(
		1.19687900512017, -0.0980208811401368, -0.0990297440797205,
		-0.0528968517574562, 1.15190312990417, -0.0989611768448433,
		-0.0529716355144438, -0.0980434501171241, 1.15107367264116);
	const float minEv = -12.47393;
	const float maxEv = 4.026069;
	float3 x = mul(inset, max(color, 1.0e-10));
	x = saturate((clamp(log2(x), minEv, maxEv) - minEv) / (maxEv - minEv));
	const float3 x2 = x * x;
	const float3 x4 = x2 * x2;
	x = 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
	return pow(max(mul(outset, x), 0.0), 2.2);
}

// Khronos PBR Neutral (2024): colors below 0.76 pass unchanged; above, highlights compress and desaturate.
float3 Neutral(float3 color)
{
	const float startCompression = 0.8 - 0.04;
	const float desaturation = 0.15;
	const float lowest = min(color.r, min(color.g, color.b));
	const float offset = lowest < 0.08 ? lowest - 6.25 * lowest * lowest : 0.04;
	color -= offset;
	const float peak = max(color.r, max(color.g, color.b));
	if (peak < startCompression)
		return color;
	const float d = 1.0 - startCompression;
	const float newPeak = 1.0 - d * d / (peak + d - startCompression);
	color *= newPeak / peak;
	const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
	return lerp(color, newPeak.xxx, g);
}

// ACES: Stephen Hill's fit of the reference rendering and sRGB output transforms.
float3 Aces(float3 color)
{
	const float3x3 input = float3x3(
		0.59719, 0.35458, 0.04823,
		0.07600, 0.90834, 0.01566,
		0.02840, 0.13383, 0.83777);
	const float3x3 output = float3x3(
		1.60475, -0.53108, -0.07367,
		-0.10208, 1.10813, -0.00605,
		-0.00327, -0.07276, 1.07602);
	const float3 v = mul(input, color);
	const float3 fitted = (v * (v + 0.0245786) - 0.000090537) / (v * (0.983729 * v + 0.4329510) + 0.238081);
	return saturate(mul(output, fitted));
}

// The grading table: N slices of N x N, blue choosing the slice, read between the two nearest slices.
float3 Grade(float3 encoded)
{
	uint width;
	uint height;
	uint levels;
	RavenTextures[Constants.Table].GetDimensions(0, width, height, levels);
	const float size = float(height);
	const float3 c = saturate(encoded) * (size - 1.0);
	const float slice = floor(c.b);
	const float t = c.b - slice;
	const float2 texel = float2(c.r + 0.5, c.g + 0.5);
	const float2 a = float2((slice * size + texel.x) / width, texel.y / height);
	const float2 b = float2((min(slice + 1.0, size - 1.0) * size + texel.x) / width, texel.y / height);
	const float3 first = RavenTextures[Constants.Table].SampleLevel(RavenSamplers[0], a, 0).rgb;
	const float3 second = RavenTextures[Constants.Table].SampleLevel(RavenSamplers[0], b, 0).rgb;
	return lerp(first, second, t);
}

// The outline over this pixel (V8): its display color in RGB and its coverage in A. The rows image holds each pixel's
// nearest outlined pixel along its row; the nearest along this column's rows is the nearest in the plane. A pixel
// covers an outline as far out as the outline's width, fading over the pixel beyond, and an outlined pixel has none:
// the line runs around objects, not over them.
float4 OutlineAt(int2 pixel)
{
	uint width;
	uint height;
	RavenTextures[Constants.Outline].GetDimensions(width, height);
	const uint none = RAVEN_OUTLINE_MAX_WIDTH * (RAVEN_OUTLINE_MAX_WIDTH + 1);
	float4 result = 0.0;
	for (int offset = -RAVEN_OUTLINE_MAX_WIDTH; offset <= RAVEN_OUTLINE_MAX_WIDTH; ++offset)
	{
		const int y = pixel.y + offset;
		if (y < 0 || y >= int(height))
			continue;
		const float4 texel = RavenTextures[Constants.Outline].Load(int3(pixel.x, y, 0));
		const uint code = uint(round(texel.a * 255.0));
		if (code >= none)
			continue;
		const float across = float(code / RAVEN_OUTLINE_MAX_WIDTH);
		if (offset == 0 && across == 0.0)
			return 0.0;
		const float reach = float(code % RAVEN_OUTLINE_MAX_WIDTH + 1u);
		const float coverage = saturate(reach + 1.0 - sqrt(across * across + float(offset * offset)));
		if (coverage > result.a)
			result = float4(texel.rgb, coverage);
	}
	return result;
}

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	float3 color = max(RavenTextures[Constants.Input].Load(int3(int2(position.xy), 0)).rgb, 0.0);
	// The lens spreads a share of the light into a glow, the mean of bloom's levels, so the image keeps its light.
	if (Constants.Bloom != 0u)
	{
		uint width;
		uint height;
		RavenTextures[Constants.Input].GetDimensions(width, height);
		const float3 glow = RavenTextures[Constants.Bloom].SampleLevel(RavenSamplers[0], position.xy / float2(width, height),
			0).rgb * (1.0 / RAVEN_BLOOM_LEVELS);
		color = lerp(color, max(glow, 0.0), Constants.BloomStrength);
	}
	color *= Constants.Balance.rgb;
	// Contrast in log space around middle grey; saturation against the luminance.
	const float contrast = Constants.Balance.w;
	if (contrast != 1.0)
		color = 0.18 * pow(max(color, 1.0e-6) / 0.18, contrast);
	const float luminance = dot(color, RavenLuminanceWeights);
	color = max(lerp(luminance.xxx, color, Constants.Saturation), 0.0);

	if (Constants.Curve == RAVEN_TONE_MAPPER_NEUTRAL)
		color = Neutral(color);
	else if (Constants.Curve == RAVEN_TONE_MAPPER_ACES)
		color = Aces(color);
	else
		color = AgX(color);
	color = saturate(color);

	if (Constants.Table != 0u)
		color = RavenDecodeSrgb(Grade(RavenEncodeSrgb(color)));
	// Outlines are display colors: drawn over the finished image, untouched by the look.
	if (Constants.Outline != 0u)
	{
		const float4 outline = OutlineAt(int2(position.xy));
		color = lerp(color, RavenDecodeSrgb(outline.rgb), outline.a);
	}
	if (Constants.EncodeSrgb != 0)
		color = RavenEncodeSrgb(color);
	return float4(color, 1.0);
}
