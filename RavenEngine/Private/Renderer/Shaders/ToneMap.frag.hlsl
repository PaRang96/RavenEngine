// The output pass (docs/VisualQualityDesign.md, T4, V5): turns the scene's exposed linear HDR image into
// display colors, and is the one place where a scene rendered smaller than its area is scaled up to it. In order: the
// upscale, sharpening after temporal anti-aliasing (V10), bloom (V8), white balance, contrast and saturation around middle grey, the camera's tone
// curve (AgX, Khronos PBR Neutral or ACES), an optional grading table on the encoded colors, outlines (V8), and sRGB
// encoding. The debug views of values and overdraw (T14) replace the look with their own scale.
#include "Raven/Bindless.hlsli"
#include "Raven/Common.hlsli"
#include "Raven/Limits.hlsli"
#include "Resample.hlsli"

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
	// The chain's level count (V10), which the glow is the mean of.
	uint BloomLevels;
	// The outline's lines and its tiles (V8, V10, OutlineEdges.comp.hlsl), 0 for no outlines.
	uint Outline;
	uint OutlineTiles;
	// RAVEN_SHOW_* (Raven/Limits.hlsli): the look, the values as they are, or overdraw counts.
	uint Show;
	// Sharpening after temporal anti-aliasing (V10), 0 for none and 1 the most.
	float Sharpening;
	// Where the scene area starts in the target (docs/EditorDesign.md, section 3.5): pixel positions minus this are
	// positions in the area, which also address the outline's images.
	int2 Origin;
	// The scene's render size over the area's size, at most 1: positions in the area times this address the scene's images.
	float2 SceneScale;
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

// The outline over this pixel (V8, V10): its display color in RGB and its coverage in A, from the edge pass. The tiles
// image says whether this pixel's tile has any line, so most pixels read one small texel and skip the lines image.
float4 OutlineAt(int2 pixel)
{
	if (RavenTextures[Constants.OutlineTiles].Load(int3(pixel / RAVEN_OUTLINE_TILE, 0)).r == 0.0)
		return 0.0;
	return RavenTextures[Constants.Outline].Load(int3(pixel, 0));
}

// The overdraw view's scale (V10, T14): display colors by how many surfaces cover the pixel, black for none, then blue,
// green, yellow and orange for one to four, red for five to seven and white for eight or more.
float3 OverdrawColor(float layers)
{
	const float3 scale[9] = { float3(0.0, 0.0, 0.0), float3(0.25, 0.45, 0.95), float3(0.2, 0.75, 0.3),
		float3(1.0, 0.85, 0.1), float3(1.0, 0.55, 0.1), float3(0.95, 0.2, 0.15), float3(0.95, 0.2, 0.15),
		float3(0.95, 0.2, 0.15), float3(1.0, 1.0, 1.0) };
	return RavenDecodeSrgb(scale[min(uint(round(max(layers, 0.0))), 8u)]);
}

// HDR colors squeezed below 1 by their luminance, and back: sharpening works on these, so a bright highlight does not
// ring into its neighbours.
float3 Compress(float3 color)
{
	return color / (1.0 + dot(color, RavenLuminanceWeights));
}

float3 Expand(float3 color)
{
	return color / max(1.0 - dot(color, RavenLuminanceWeights), 0.01);
}

// Whether the scene has fewer pixels than its area, so it is read between its texels.
bool IsUpscaled()
{
	return any(Constants.SceneScale != 1.0);
}

// The compressed scene color offset area pixels from position, for sharpening. size is the scene image's.
float3 Neighbour(float2 position, int2 offset, float2 size)
{
	float3 color;
	if (IsUpscaled())
		color = RavenTextures[Constants.Input].SampleLevel(RavenSamplers[0],
			(position + float2(offset)) * Constants.SceneScale / size, 0).rgb;
	else
		color = RavenTextures[Constants.Input].Load(int3(clamp(int2(position) + offset, 0, int2(size) - 1), 0)).rgb;
	return Compress(max(color, 0.0));
}

// Contrast-adaptive sharpening (V10), after AMD's CAS (Lottes): the four nearest pixels are subtracted with a weight
// that falls where the neighbourhood already spans much of the range, so strong edges do not get halos while soft
// detail, which temporal anti-aliasing and the upscale blur a little, gains contrast.
float3 Sharpen(float2 position, float3 center, float2 size)
{
	const float3 e = Compress(center);
	const float3 b = Neighbour(position, int2(0, -1), size);
	const float3 d = Neighbour(position, int2(-1, 0), size);
	const float3 f = Neighbour(position, int2(1, 0), size);
	const float3 h = Neighbour(position, int2(0, 1), size);
	// The neighbourhood's luminance range decides the weight: none at black, white or a full-range edge.
	const float lb = dot(b, RavenLuminanceWeights);
	const float ld = dot(d, RavenLuminanceWeights);
	const float le = dot(e, RavenLuminanceWeights);
	const float lf = dot(f, RavenLuminanceWeights);
	const float lh = dot(h, RavenLuminanceWeights);
	const float low = min(le, min(min(lb, ld), min(lf, lh)));
	const float high = max(le, max(max(lb, ld), max(lf, lh)));
	const float amount = sqrt(saturate(min(low, 1.0 - high) / max(high, 1.0e-4)));
	// At most -1/5 per neighbour, CAS's strongest.
	const float weight = -0.2 * Constants.Sharpening * amount;
	return Expand(max((e + weight * (b + d + f + h)) / (1.0 + 4.0 * weight), 0.0));
}

// The camera's look (V5) over an exposed linear color, with bloom's glow at uv (V8): linear display colors from 0 to 1.
float3 Look(float3 color, float2 uv)
{
	// The lens spreads a share of the light into a glow, the mean of bloom's levels, so the image keeps its light.
	if (Constants.Bloom != 0u)
	{
		const float3 glow = RavenTextures[Constants.Bloom].SampleLevel(RavenSamplers[0], uv, 0).rgb /
			float(Constants.BloomLevels);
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
	return color;
}

float4 PSMain(float4 screen : SV_Position) : SV_Target0
{
	const float2 position = screen.xy - float2(Constants.Origin);
	uint width;
	uint height;
	RavenTextures[Constants.Input].GetDimensions(width, height);
	const float2 size = float2(width, height);
	const float2 texel = position * Constants.SceneScale;
	const float2 uv = texel / size;
	// The debug views show values and counts, which a filter would mix, so they take the nearest texel.
	float3 input;
	if (IsUpscaled() && Constants.Show == RAVEN_SHOW_LOOK)
		input = SampleCatmullRom(RavenTextures[Constants.Input], RavenSamplers[0], uv, size);
	else
		input = RavenTextures[Constants.Input].Load(int3(int2(texel), 0)).rgb;
	float3 color;
	if (Constants.Show == RAVEN_SHOW_OVERDRAW)
		color = OverdrawColor(input.r);
	// Values from 0 to 1 as they are, 0.5 the display's middle grey.
	else if (Constants.Show == RAVEN_SHOW_VALUES)
		color = RavenDecodeSrgb(saturate(input));
	else if (Constants.Sharpening > 0.0)
		color = Look(Sharpen(position, max(input, 0.0), size), uv);
	else
		color = Look(max(input, 0.0), uv);
	// Outlines are display colors: drawn over the finished image, untouched by the look.
	if (Constants.Outline != 0u)
	{
		const float4 outline = OutlineAt(int2(position));
		color = lerp(color, RavenDecodeSrgb(outline.rgb), outline.a);
	}
	if (Constants.EncodeSrgb != 0)
		color = RavenEncodeSrgb(color);
	return float4(color, 1.0);
}
