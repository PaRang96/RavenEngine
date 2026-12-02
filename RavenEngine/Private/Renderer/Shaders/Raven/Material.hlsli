// Engine interface for lit fragment shaders, version 3 (docs/RenderingContentDesign.md, B0
// contract 1; docs/GpuDrivenDesign.md, G4; docs/VisualQualityDesign.md, V2). Version 3 adds the
// tangent, the physically based surface (RavenGetSurface, RavenShade) and real-world light units; the
// light inputs of version 2 are gone, since lighting reads the frame uniform.
//
// Write lit fragment shaders against these declarations and functions; editing this file
// reloads every watched lit shader. Declaring the same bindings and inputs directly is an
// advanced path whose layout may change between engine versions. A shader may read any subset of
// the inputs and resources.
#ifndef RAVEN_MATERIAL_HLSLI
#define RAVEN_MATERIAL_HLSLI

#include "GpuScene.hlsli"
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<FrameData> RavenFrameData;
// The local lights and each cluster's list of them (docs/VisualQualityDesign.md, V6).
[[vk::binding(1, 1)]] StructuredBuffer<RavenLightData> RavenLights;
[[vk::binding(2, 1)]] StructuredBuffer<uint2> RavenClusterRanges;
[[vk::binding(3, 1)]] StructuredBuffer<uint> RavenClusterIndices;
// Each local shadow tile's world-to-clip matrix (V6b).
[[vk::binding(4, 1)]] StructuredBuffer<RavenShadowMatrix> RavenShadowMatrices;
[[vk::binding(RAVEN_SCENE_MATERIALS, 2)]] StructuredBuffer<MaterialData> RavenMaterials;
[[vk::binding(RAVEN_SCENE_MATERIAL_VALUES, 2)]] StructuredBuffer<float4> RavenMaterialValues;

struct RavenFragmentInput
{
	// Vertex color times the object tint and material base color.
	[[vk::location(0)]] float3 Color : COLOR0;
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(2)]] float3 Normal : NORMAL;
	// World-space tangent along +U; W is the bitangent's sign: bitangent = cross(normal, tangent) * w.
	[[vk::location(3)]] float4 Tangent : TANGENT;
	// The base-color texture's bindless element (version 1); RavenMaterialTexture reads any slot.
	[[vk::location(6)]] nointerpolation uint Texture : TEXCOORD3;
	// The material's slot in RavenMaterials.
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
	[[vk::location(8)]] float3 WorldPosition : TEXCOORD5;
	// Clip-space position in the previous frame, for motion vectors (docs/VisualQualityDesign.md, V-C).
	[[vk::location(9)]] float4 PreviousClip : TEXCOORD6;
	// The pixel's position in the render target.
	float4 Position : SV_Position;
};

// What a scene fragment program writes: its color and its motion since the previous frame. A material
// shader returns only the color; the engine adds the motion (Renderer/MaterialFile.cpp).
struct RavenSceneOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
};

// The motion that tells temporal anti-aliasing to follow the camera through the depth instead: written by
// surfaces that do not know their own motion, such as sprites and debug lines.
static const float2 RavenCameraMotion = float2(65504.0, 65504.0);

struct RavenFrame
{
	// Seconds since the renderer started, and since the previous frame.
	float Time;
	float Delta;
	float3 CameraPosition;
};

RavenFrame RavenGetFrame()
{
	RavenFrame frame;
	frame.Time = RavenFrameData.Time.x;
	frame.Delta = RavenFrameData.Time.y;
	frame.CameraPosition = RavenFrameData.CameraPosition.xyz;
	return frame;
}

// One of the material's four texture slots (0 is the base color), sampled with that slot's sampler.
float4 RavenMaterialTexture(RavenFragmentInput input, uint slot, float2 uv)
{
	const MaterialData material = RavenMaterials[input.Material];
	const uint element = material.Textures[slot];
	// A branch rather than an indexed sampler array, which would need another device feature.
	if (material.Samplers[slot] == 1)
		return RavenTextures[NonUniformResourceIndex(element)].Sample(RavenSamplers[1], uv);
	return RavenTextures[NonUniformResourceIndex(element)].Sample(RavenSamplers[0], uv);
}

// A texture parameter of a material shader (FD-19): the material file names it, and its type says
// whether it repeats or clamps at the edges.
struct RavenClampTexture
{
	uint Element;
	uint3 Padding;
};

struct RavenRepeatTexture
{
	uint Element;
	uint3 Padding;
};

float4 RavenSample(RavenClampTexture parameter, float2 uv)
{
	return RavenTextures[NonUniformResourceIndex(parameter.Element)].Sample(RavenSamplers[0], uv);
}

float4 RavenSample(RavenRepeatTexture parameter, float2 uv)
{
	return RavenTextures[NonUniformResourceIndex(parameter.Element)].Sample(RavenSamplers[1], uv);
}

// A material shader's parameters (FD-19): declare one struct of float4 values and Raven*Texture
// members, at most 16 values and 4 textures, then name it here and read it with RavenGetParameters.
// The material file sets them by member name; the engine reads the names from the compiled shader.
//
//   struct GlowMaterial { RavenClampTexture BaseColor; RavenRepeatTexture Noise; float4 EdgeColor; };
//   RAVEN_MATERIAL_PARAMETERS(GlowMaterial)
//   ... const GlowMaterial parameters = RavenGetParameters(input);
#define RAVEN_MATERIAL_PARAMETERS(Type) \
	[[vk::binding(RAVEN_SCENE_MATERIAL_VALUES, 2)]] StructuredBuffer<Type> RavenParameterBlocks; \
	Type RavenGetParametersOf(uint materialSlot) \
	{ \
		const MaterialData material = RavenMaterials[materialSlot]; \
		return RavenParameterBlocks[material.ValueOffset / max(material.ValueCount, 1u)]; \
	} \
	Type RavenGetParameters(RavenFragmentInput input) \
	{ \
		return RavenGetParametersOf(input.Material); \
	}

// The vertex offset hook (B0 contract 2): a material shader that moves its vertices defines the
// largest distance it moves them, then the function, before or after this include:
//
//   #define RAVEN_OFFSET_BOUND 0.25    // metres; culling grows the object's bounds by it
//   float3 RavenOffset(RavenOffsetInput input) { return float3(0, 0, sin(input.WorldPosition.x) * 0.2); }
//
// The engine runs it after the object transform, in world space, and clamps the result to the bound.
// It may read the material's values with RavenGetParametersOf(input.Material), the time with
// RavenGetFrame(), and textures with SampleLevel (the vertex stage has no implicit mip level). Normals are not re-derived; define RAVEN_OFFSET_NORMAL and
// float3 RavenOffsetNormal(RavenOffsetInput input, float3 normal) to return new ones.
struct RavenOffsetInput
{
	// The vertex in the mesh's own space.
	float3 Position;
	float3 Normal;
	// After the object transform, before the offset.
	float3 WorldPosition;
	float3 WorldNormal;
	float2 UV;
	// Vertex color times the object tint and material base color.
	float3 Color;
	uint Material;
};

// One 16-byte member of the material's parameter block, in declaration order; zero past them.
float4 RavenMaterialValue(RavenFragmentInput input, uint index)
{
	const MaterialData material = RavenMaterials[input.Material];
	return index < material.ValueCount ? RavenMaterialValues[material.ValueOffset + index] : float4(0, 0, 0, 0);
}

// Set by the engine's cut-out lit pipeline (docs/VisualQualityDesign.md, V2): RavenClipAlpha discards texels
// below the material's alpha-cutoff.
[[vk::constant_id(0)]] const bool RavenMaterialCutout = false;

// The material's texture coordinates: the mesh's UV times the material's uv-scale plus its uv-offset.
float2 RavenMaterialUV(RavenFragmentInput input)
{
	const MaterialData material = RavenMaterials[input.Material];
	return input.UV * material.UvTransform.xy + material.UvTransform.zw;
}

// The material's base color: its base-color texture sampled at the material's UV, times the input color.
float4 RavenSampleBaseColor(RavenFragmentInput input)
{
	const float4 texel = RavenMaterialTexture(input, 0, RavenMaterialUV(input));
	return float4(texel.rgb * input.Color, texel.a);
}

// A physically based surface in the glTF metallic-roughness model (docs/VisualQualityDesign.md, T6).
struct RavenSurface
{
	// Linear base color: the albedo of dielectrics, the reflectance of metals.
	float3 BaseColor;
	// The base color's alpha: the texture's times the material's.
	float Alpha;
	// 0 for dielectrics, 1 for metals.
	float Metallic;
	// Perceptual roughness: 0 is a mirror, 1 fully rough.
	float Roughness;
	// How much ambient light reaches the point, 0 to 1.
	float Occlusion;
	// Unit world-space shading normal.
	float3 Normal;
	// Emitted luminance in cd/m².
	float3 Emissive;
};

// The surface the material file describes: the base color, the normal map, the packed
// occlusion-roughness-metallic map and the emissive map, each times the material's factors. A shader
// may change any member before passing it to RavenShade.
RavenSurface RavenGetSurface(RavenFragmentInput input)
{
	const MaterialData material = RavenMaterials[input.Material];
	const float2 uv = RavenMaterialUV(input);
	RavenSurface surface;
	const float4 base = RavenMaterialTexture(input, 0, uv);
	surface.BaseColor = base.rgb * input.Color;
	surface.Alpha = base.a * material.BaseColor.a;
	float3 normal = normalize(input.Normal);
	if (material.Textures.y != 0)
	{
		// Tangent space as MikkTSpace builds it; OpenGL-convention maps (+Y up), as glTF defines them.
		float3 tangentNormal = RavenMaterialTexture(input, 1, uv).xyz * 2.0 - 1.0;
		tangentNormal.xy *= material.Surface.z;
		const float3 tangent = normalize(input.Tangent.xyz - normal * dot(normal, input.Tangent.xyz));
		const float3 bitangent = cross(normal, tangent) * (input.Tangent.w < 0.0 ? -1.0 : 1.0);
		normal = normalize(tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z);
	}
	surface.Normal = normal;
	const float3 orm = material.Textures.z != 0 ? RavenMaterialTexture(input, 2, uv).rgb : float3(1.0, 1.0, 1.0);
	surface.Occlusion = lerp(1.0, orm.r, material.Surface.w);
	surface.Roughness = saturate(material.Surface.y * orm.g);
	surface.Metallic = saturate(material.Surface.x * orm.b);
	const float3 emissive = material.Textures.w != 0 ? RavenMaterialTexture(input, 3, uv).rgb : float3(1.0, 1.0, 1.0);
	surface.Emissive = material.Emissive.rgb * material.Emissive.w * emissive;
	return surface;
}

// Discards the fragment when the cut-out pipeline draws it and alpha is below the material's cutoff.
void RavenClipAlpha(RavenFragmentInput input, float alpha)
{
	if (RavenMaterialCutout)
		clip(alpha - RavenMaterials[input.Material].AlphaCutoff);
}

static const float RavenPi = 3.14159265;

// How far the surface moved on screen since the previous frame, in texture coordinates: this frame's
// position without jitter less the previous frame's.
float2 RavenMotion(RavenFragmentInput input)
{
	const float2 current = (input.Position.xy * RavenFrameData.Jitter.zw) * 2.0 - 1.0 - RavenFrameData.Jitter.xy;
	const float2 previous = input.PreviousClip.xy / max(input.PreviousClip.w, 1.0e-6);
	return (current - previous) * 0.5;
}

// A scene fragment program's result: the color and the surface's motion.
RavenSceneOutput RavenOutput(RavenFragmentInput input, float4 color)
{
	RavenSceneOutput output;
	output.Color = color;
	output.Motion = RavenMotion(input);
	return output;
}

// GGX normal distribution.
float RavenDistribution(float noh, float alpha)
{
	const float a2 = alpha * alpha;
	const float d = noh * noh * (a2 - 1.0) + 1.0;
	return a2 / (RavenPi * d * d);
}

// Height-correlated Smith visibility for GGX, which includes the 1 / (4 n.l n.v) of the BRDF.
float RavenVisibility(float nov, float nol, float alpha)
{
	const float a2 = alpha * alpha;
	const float lambdaV = nol * sqrt(nov * nov * (1.0 - a2) + a2);
	const float lambdaL = nov * sqrt(nol * nol * (1.0 - a2) + a2);
	return 0.5 / max(lambdaV + lambdaL, 1.0e-5);
}

float3 RavenFresnel(float3 f0, float voh)
{
	return f0 + (1.0 - f0) * pow(1.0 - voh, 5.0);
}

// The split-sum environment BRDF, analytic (Karis): the scale and bias applied to F0 for light arriving from
// every direction. The precomputed table replaces it once the sky's maps exist (V4).
float2 RavenEnvironmentBrdf(float nov, float roughness)
{
	const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
	const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
	const float4 r = roughness * c0 + c1;
	const float a004 = min(r.x * r.x, exp2(-9.28 * nov)) * r.x + r.y;
	return float2(-1.04, 1.04) * a004 + r.zw;
}

// One of the sky's maps (docs/VisualQualityDesign.md, V4), an equirectangular image, in a world direction at a
// level of detail: u = 0.5 looks along +X, v = 0 is the zenith (Raven/Renderer/SkyImage.hpp).
float3 RavenSampleSky(uint element, float3 direction, float lod)
{
	float2 uv = float2(0.5 - atan2(direction.y, direction.x) / (2.0 * RavenPi), acos(clamp(direction.z, -1.0, 1.0)) / RavenPi);
	uint width;
	uint height;
	uint levels;
	RavenTextures[NonUniformResourceIndex(element)].GetDimensions(0, width, height, levels);
	const float rows = max(float(height) * exp2(-lod), 1.0);
	uv.y = clamp(uv.y, 0.5 / rows, 1.0 - 0.5 / rows);
	return RavenTextures[NonUniformResourceIndex(element)].SampleLevel(RavenSamplers[1], uv, lod).rgb;
}

// A 3 x 3 bilinear percentage-closer filter of a reverse-Z depth image (docs/VisualQualityDesign.md, T8): the share
// of the texels around texelPosition (in texels, less half a texel) whose stored depth is not nearer the light than
// depth. It averages three bilinear lookups a texel apart along each axis, centred on the position: four gathers
// cover the 4 x 4 texels from base - 1 to base + 2, weighted (1 - f, 1, 1, f), so the result moves smoothly as the
// position crosses texels and reads at most RAVEN_SHADOW_FILTER_REACH texels away. texel is one over the image's
// size.
float RavenShadowFilter(uint element, float2 texelPosition, float2 texel, float depth)
{
	const float2 base = floor(texelPosition);
	const float2 f = texelPosition - base;
	// Gather order: (0, 1), (1, 1), (1, 0), (0, 0) of the 2 x 2 texels around the coordinate.
	const float4 g00 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(0.0, 0.0)) * texel), depth);
	const float4 g10 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(2.0, 0.0)) * texel), depth);
	const float4 g01 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(0.0, 2.0)) * texel), depth);
	const float4 g11 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(2.0, 2.0)) * texel), depth);
	// Rows of the 4 x 4 block, weighted (1 - f, 1, 1, f) along each axis.
	const float4 row0 = float4(g00.w, g00.z, g10.w, g10.z);
	const float4 row1 = float4(g00.x, g00.y, g10.x, g10.y);
	const float4 row2 = float4(g01.w, g01.z, g11.w, g11.z);
	const float4 row3 = float4(g01.x, g01.y, g11.x, g11.y);
	const float4 weights = float4(1.0 - f.x, 1.0, 1.0, f.x);
	const float4 rows = float4(dot(row0, weights), dot(row1, weights), dot(row2, weights), dot(row3, weights));
	return dot(rows, float4(1.0 - f.y, 1.0, 1.0, f.y)) / 9.0;
}

// Shadow texels a receiver moves along its geometric normal: more at grazing light (0 facing the light, 1 edge-on).
float RavenShadowNormalOffset(float grazing)
{
	return RAVEN_SHADOW_NORMAL_OFFSET + RAVEN_SHADOW_GRAZING_OFFSET * grazing;
}

// How much of the sun reaches a world position through one shadow cascade, 0 to 1, or -1 when the
// position lies outside the cascade's square (docs/VisualQualityDesign.md, T8).
float RavenShadowCascade(uint cascade, float3 position)
{
	const uint column = cascade * 4;
	const float4 clip = RavenFrameData.ShadowViewProjection[column] * position.x +
		RavenFrameData.ShadowViewProjection[column + 1] * position.y +
		RavenFrameData.ShadowViewProjection[column + 2] * position.z + RavenFrameData.ShadowViewProjection[column + 3];
	const float2 local = clip.xy * 0.5 + 0.5;
	const float texel = RavenFrameData.Shadow.z;
	const float share = RavenFrameData.Shadow.w;
	// The filter's reach keeps it inside the cascade's own square of the atlas.
	const float margin = RAVEN_SHADOW_FILTER_REACH * texel / share;
	if (any(local < margin) || any(local > 1.0 - margin))
		return -1.0;
	const float2 atlas = (local + float2(cascade & 1u, cascade >> 1u)) * share;
	// Reverse-Z: a larger stored depth is nearer the sun. Receivers nearer than the cascade's near plane
	// compare as nearest.
	const float depth = min(clip.z, 1.0);
	return RavenShadowFilter(asuint(RavenFrameData.Shadow.x), atlas / texel - 0.5, texel, depth);
}

// Metres along the camera's forward axis to a world position.
float RavenViewDepth(float3 position)
{
	const float4 row = float4(RavenFrameData.View[0].z, RavenFrameData.View[1].z, RavenFrameData.View[2].z,
		RavenFrameData.View[3].z);
	return -dot(row, float4(position, 1.0));
}

// The cascade that shades a view depth, or the cascade count beyond the last.
uint RavenShadowCascadeAt(float viewDepth)
{
	const uint count = asuint(RavenFrameData.Shadow.y);
	uint cascade = 0;
	while (cascade < count && viewDepth >= RavenFrameData.ShadowEnds[cascade])
		++cascade;
	return cascade;
}

// How much of the sun reaches a surface, 0 to 1 (docs/VisualQualityDesign.md, T8). The position moves
// along the geometric normal by a texel or two, more at grazing light, so a surface does not shadow
// itself; near its end each cascade fades into the next, and the last into full light.
float RavenSunShadow(float3 position, float3 geometricNormal)
{
	const uint count = asuint(RavenFrameData.Shadow.y);
	if (count == 0)
		return 1.0;
	const float viewDepth = RavenViewDepth(position);
	const uint cascade = RavenShadowCascadeAt(viewDepth);
	if (cascade >= count)
		return 1.0;
	const float grazing = 1.0 - saturate(dot(geometricNormal, -RavenFrameData.SunDirection.xyz));
	const float offset = RavenShadowNormalOffset(grazing);
	const float lit = RavenShadowCascade(cascade, position + geometricNormal * RavenFrameData.ShadowTexels[cascade] * offset);
	const bool outside = lit < 0.0;
	const float blendStart = RavenFrameData.ShadowBlendStarts[cascade];
	if (!outside && viewDepth <= blendStart)
		return lit;
	// The next cascade takes over at the fade, or at once where this one's square ends.
	float next = 1.0;
	if (cascade + 1 < count)
	{
		next = RavenShadowCascade(cascade + 1,
			position + geometricNormal * RavenFrameData.ShadowTexels[cascade + 1] * offset);
		next = next < 0.0 ? 1.0 : next;
	}
	if (outside)
		return next;
	const float t = saturate((viewDepth - blendStart) / max(RavenFrameData.ShadowEnds[cascade] - blendStart, 1.0e-4));
	return lerp(lit, next, t);
}

// The cascade debug view's tint (Debug.x 1): red, green, blue and yellow, white beyond the last cascade.
float3 RavenShadowCascadeTint(float3 position)
{
	const uint cascade = RavenShadowCascadeAt(RavenViewDepth(position));
	const float3 tints[5] = { float3(1.0, 0.35, 0.35), float3(0.35, 1.0, 0.35), float3(0.4, 0.55, 1.0),
		float3(1.0, 0.9, 0.3), float3(1.0, 1.0, 1.0) };
	return tints[min(cascade, 4u)];
}

// Light from local lights falls off with the square of distance and fades smoothly to nothing at its range
// (the windowing of Karis 2013), so a light's reach can be cut without a visible edge.
float RavenLightFalloff(float distanceSquared, float range)
{
	const float ratio = distanceSquared / (range * range);
	const float window = saturate(1.0 - ratio * ratio);
	return window * window / max(distanceSquared, 1.0e-4);
}

// GGX specular for light from direction l, at roughness alpha.
float3 RavenSpecular(float3 n, float3 v, float3 l, float alpha, float3 f0, float3 energy)
{
	const float3 h = normalize(v + l);
	const float nov = max(dot(n, v), 1.0e-4);
	const float nol = saturate(dot(n, l));
	return RavenDistribution(saturate(dot(n, h)), alpha) * RavenVisibility(nov, nol, alpha) *
		RavenFresnel(f0, saturate(dot(v, h))) * energy;
}

// The irradiance over luminance a surface with normal n at position p receives from a rectangle's corners: the
// polygon's form factor (Lambert), zero for a rectangle behind the surface.
float RavenRectangleIrradiance(float3 p, float3 n, float3 corners[4])
{
	float3 toCorner[4];
	[unroll]
	for (uint i = 0; i < 4; ++i)
		toCorner[i] = normalize(corners[i] - p);
	float sum = 0.0;
	float3 facing = 0.0;
	[unroll]
	for (uint i = 0; i < 4; ++i)
	{
		const float3 a = toCorner[i];
		const float3 b = toCorner[(i + 1) % 4];
		const float3 edge = cross(a, b);
		const float lengthSquared = dot(edge, edge);
		if (lengthSquared < 1.0e-12)
			continue;
		const float3 weighted = acos(clamp(dot(a, b), -1.0, 1.0)) * edge * rsqrt(lengthSquared);
		sum += dot(weighted, n);
		facing += weighted;
	}
	// The corners' winding gives the sign: the vector sum points toward the rectangle as seen from p.
	const float3 toward = toCorner[0] + toCorner[1] + toCorner[2] + toCorner[3];
	if (dot(facing, toward) < 0.0)
		sum = -sum;
	return max(sum * 0.5, 0.0);
}

// How much of a local light reaches a surface past its shadow, 0 to 1 (docs/VisualQualityDesign.md, V6b); 1 for a
// light without one. A point or sphere light's cube face is the major axis from the light; the position moves along
// the geometric normal by a texel or two of the shadow at its distance, more at grazing light, as the sun's does.
float RavenLocalShadow(RavenLightData light, float3 position, float3 geometricNormal, float3 l)
{
	const uint first = asuint(light.Cone.z);
	if (first == 0u)
		return 1.0;
	const float distance = length(position - light.PositionRange.xyz);
	const float grazing = 1.0 - saturate(dot(geometricNormal, l));
	const float3 receiver = position + geometricNormal * (light.Cone.w * distance * RavenShadowNormalOffset(grazing));
	const float3 fromLight = receiver - light.PositionRange.xyz;
	uint tile = first - 1u;
	const uint lightShape = asuint(light.Color.w);
	if (lightShape == RAVEN_LIGHT_POINT || lightShape == RAVEN_LIGHT_SPHERE)
	{
		const float3 axis = abs(fromLight);
		if (axis.x >= axis.y && axis.x >= axis.z)
			tile += fromLight.x < 0.0 ? 1u : 0u;
		else if (axis.y >= axis.z)
			tile += fromLight.y < 0.0 ? 3u : 2u;
		else
			tile += fromLight.z < 0.0 ? 5u : 4u;
	}
	const RavenShadowMatrix matrix = RavenShadowMatrices[tile];
	const float4 clip = matrix.Columns[0] * receiver.x + matrix.Columns[1] * receiver.y + matrix.Columns[2] * receiver.z +
		matrix.Columns[3];
	if (clip.w <= 1.0e-6)
		return 1.0;
	const float3 projected = clip.xyz / clip.w;
	const float2 local = projected.xy * 0.5 + 0.5;
	// Beyond a rect's shadow view its light is unshadowed.
	if (any(local < 0.0) || any(local > 1.0))
		return 1.0;
	const uint perRow = asuint(RavenFrameData.LocalShadows.y);
	const float2 corner = float2(tile % perRow, tile / perRow) * RAVEN_LOCAL_SHADOW_TILE;
	// The filter's texels stay inside the tile.
	const float2 inside = clamp(local * RAVEN_LOCAL_SHADOW_TILE, RAVEN_SHADOW_FILTER_REACH - 0.5,
		RAVEN_LOCAL_SHADOW_TILE - RAVEN_SHADOW_FILTER_REACH);
	return RavenShadowFilter(asuint(RavenFrameData.LocalShadows.x), corner + inside - 0.5, RavenFrameData.LocalShadows.zw,
		min(projected.z, 1.0));
}

// The local lights of this pixel's cluster (docs/VisualQualityDesign.md, V6): point, sphere, spot and rect, in
// real-world units, the nearest shadowed (V6b). Sphere and rect highlights come from the most representative point on
// the light (Karis 2013; Drobot 2014), with the lobe widened to keep their energy.
float3 RavenLocalLights(RavenFragmentInput input, RavenSurface surface, float3 v, float roughness, float3 f0,
	float3 diffuseColor, float3 energy)
{
	const uint count = asuint(RavenFrameData.LocalLights.x);
	if (count == 0u)
		return 0.0;
	const float viewDepth = RavenViewDepth(input.WorldPosition);
	const uint slice = uint(clamp(log2(max(viewDepth, 1.0e-4)) * RavenFrameData.Clusters.x + RavenFrameData.Clusters.y, 0.0,
		RAVEN_CLUSTER_SLICES - 1.0));
	const uint2 tile = min(uint2(input.Position.xy / RavenFrameData.Clusters.zw),
		uint2(RAVEN_CLUSTER_TILES_X - 1, RAVEN_CLUSTER_TILES_Y - 1));
	const uint2 range = RavenClusterRanges[(slice * RAVEN_CLUSTER_TILES_Y + tile.y) * RAVEN_CLUSTER_TILES_X + tile.x];
	const float3 n = surface.Normal;
	const float3 p = input.WorldPosition;
	const float alpha = roughness * roughness;
	const float3 r = reflect(-v, n);
	const float3 geometric = normalize(input.Normal);
	float3 result = 0.0;
	for (uint i = 0; i < range.y; ++i)
	{
		const RavenLightData light = RavenLights[RavenClusterIndices[range.x + i]];
		const float3 toLight = light.PositionRange.xyz - p;
		const float distanceSquared = dot(toLight, toLight);
		const float falloff = RavenLightFalloff(distanceSquared, light.PositionRange.w);
		if (falloff <= 0.0)
			continue;
		const float3 l = toLight * rsqrt(max(distanceSquared, 1.0e-8));
		const uint shape = asuint(light.Color.w);
		if (shape == RAVEN_LIGHT_RECT)
		{
			// Rect: shines from its front only.
			const float3 forward = light.Forward.xyz;
			if (dot(-toLight, forward) <= 0.0)
				continue;
			const float3 right = light.Right.xyz * light.Forward.w;
			const float3 up = cross(light.Right.xyz, forward) * light.Right.w;
			float3 corners[4] = { light.PositionRange.xyz - right - up, light.PositionRange.xyz + right - up,
				light.PositionRange.xyz + right + up, light.PositionRange.xyz - right + up };
			const float window = saturate(1.0 - pow(distanceSquared / (light.PositionRange.w * light.PositionRange.w), 2.0));
			const float shadow = RavenLocalShadow(light, p, geometric, l);
			if (shadow <= 0.0)
				continue;
			const float irradiance = RavenRectangleIrradiance(p, n, corners) * window * window * shadow;
			float3 lit = diffuseColor / RavenPi * irradiance;
			// The highlight: where the reflected ray meets the panel's plane, kept within the panel.
			const float along = dot(forward, r);
			float3 nearest = light.PositionRange.xyz;
			if (along < -1.0e-4)
			{
				const float t = dot(light.PositionRange.xyz - p, forward) / along;
				const float3 hit = p + r * max(t, 0.0) - light.PositionRange.xyz;
				nearest += light.Right.xyz * clamp(dot(hit, light.Right.xyz), -light.Forward.w, light.Forward.w) +
					cross(light.Right.xyz, forward) * clamp(dot(hit, cross(light.Right.xyz, forward)), -light.Right.w, light.Right.w);
			}
			const float3 toNearest = nearest - p;
			const float nearestSquared = max(dot(toNearest, toNearest), 1.0e-6);
			const float3 specularDirection = toNearest * rsqrt(nearestSquared);
			const float area = 4.0 * light.Forward.w * light.Right.w;
			const float equivalentRadius = sqrt(area / RavenPi);
			const float widened = saturate(alpha + equivalentRadius / (2.0 * sqrt(nearestSquared)));
			const float normalization = (alpha * alpha) / max(widened * widened, 1.0e-6);
			const float solidAngle = area * saturate(dot(-specularDirection, forward)) / nearestSquared;
			lit += RavenSpecular(n, v, specularDirection, widened, f0, energy) * saturate(dot(n, specularDirection)) *
				solidAngle * normalization * window * window * shadow;
			result += lit * light.Color.rgb;
			continue;
		}
		const float nol = saturate(dot(n, l));
		if (nol <= 0.0)
			continue;
		float intensity = falloff;
		if (shape == RAVEN_LIGHT_SPOT)
		{
			// Spot: full inside the inner angle, nothing past the outer one, smooth between.
			const float cone = saturate((dot(-l, light.Forward.xyz) - light.Cone.x) * light.Cone.y);
			intensity *= cone * cone;
			if (intensity <= 0.0)
				continue;
		}
		intensity *= RavenLocalShadow(light, p, geometric, l);
		if (intensity <= 0.0)
			continue;
		float3 specularDirection = l;
		float normalization = 1.0;
		float lobe = alpha;
		if (shape == RAVEN_LIGHT_SPHERE && light.Forward.w > 0.0)
		{
			// Sphere: the highlight comes from the point of the ball nearest the reflected ray.
			const float3 centerToRay = dot(toLight, r) * r - toLight;
			const float3 closest = toLight + centerToRay * saturate(light.Forward.w * rsqrt(max(dot(centerToRay, centerToRay), 1.0e-8)));
			specularDirection = normalize(closest);
			lobe = saturate(alpha + light.Forward.w / (2.0 * sqrt(distanceSquared)));
			normalization = (alpha * alpha) / max(lobe * lobe, 1.0e-6);
		}
		const float3 specular = RavenSpecular(n, v, specularDirection, lobe, f0, energy) * normalization;
		result += (diffuseColor / RavenPi + specular) * light.Color.rgb * intensity * nol;
	}
	return result;
}

// The surface lit by the sun and the sky in real-world units and exposed by the camera
// (docs/VisualQualityDesign.md, V-D), with the sun's cascaded shadow (T8), the sky's reflections and diffuse
// light (V4) and the local lights (V6): GGX specular with height-correlated Smith visibility and Schlick
// Fresnel, Lambert diffuse, and multiple-scattering energy compensation, so rough metals do not darken.
// Unlit materials return their base color as it should appear on screen, without exposure.
float3 RavenShade(RavenFragmentInput input, RavenSurface surface)
{
	const MaterialData material = RavenMaterials[input.Material];
	if ((material.Flags & RAVEN_MATERIAL_LIT) == 0)
		return surface.BaseColor;
	const float3 n = surface.Normal;
	const float3 v = normalize(RavenFrameData.CameraPosition.xyz - input.WorldPosition);
	const float3 l = -RavenFrameData.SunDirection.xyz;
	const float3 h = normalize(v + l);
	const float nov = max(dot(n, v), 1.0e-4);
	const float nol = saturate(dot(n, l));
	const float noh = saturate(dot(n, h));
	const float voh = saturate(dot(v, h));
	const float roughness = clamp(surface.Roughness, 0.045, 1.0);
	const float alpha = roughness * roughness;
	const float3 f0 = lerp(float3(0.04, 0.04, 0.04), surface.BaseColor, surface.Metallic);
	const float3 diffuseColor = surface.BaseColor * (1.0 - surface.Metallic);
	// The sky's maps, once built (V4); before that, the even sky light and the analytic split-sum terms.
	const uint reflections = asuint(RavenFrameData.Environment.x);
	const float2 environment = reflections != 0 ?
		RavenTextures[NonUniformResourceIndex(asuint(RavenFrameData.Environment.z))].SampleLevel(RavenSamplers[0],
			float2(nov, roughness), 0).rg : RavenEnvironmentBrdf(nov, roughness);
	const float3 energy = 1.0 + f0 * (1.0 / max(environment.x + environment.y, 1.0e-3) - 1.0);

	const float3 specular = RavenDistribution(noh, alpha) * RavenVisibility(nov, nol, alpha) *
		RavenFresnel(f0, voh) * energy;
	// The sun's shadow, sampled only where the sun reaches the surface.
	const float shadow = nol > 0.0 ? RavenSunShadow(input.WorldPosition, normalize(input.Normal)) : 0.0;
	const float3 sun = (diffuseColor / RavenPi + specular) * RavenFrameData.SunIlluminance.rgb * nol * shadow;
	float3 sky;
	if (reflections != 0)
	{
		// Reflections from the level whose roughness matches the surface's, diffuse light from the normal.
		const float levels = float(asuint(RavenFrameData.Environment.w));
		const float3 reflected = RavenSampleSky(reflections, reflect(-v, n), roughness * (levels - 1.0));
		const float3 diffuse = RavenSampleSky(asuint(RavenFrameData.Environment.y), n, 0.0);
		sky = (diffuseColor * diffuse + reflected * (f0 * environment.x + environment.y) * energy) * surface.Occlusion;
	}
	else
		sky = (diffuseColor + (f0 * environment.x + environment.y) * energy) * RavenFrameData.SkyLuminance.rgb *
			surface.Occlusion;
	const float3 local = RavenLocalLights(input, surface, v, roughness, f0, diffuseColor, energy);
	float3 color = (sun + sky + local + surface.Emissive) * RavenFrameData.Exposure.x;
	if (asuint(RavenFrameData.Debug.x) == 1u)
		color *= RavenShadowCascadeTint(input.WorldPosition);
	return color;
}

// A plain surface of the given albedo with the material's own roughness, metallic and emission: what
// version-2 shaders called; kept so they need no change.
float3 RavenApplyLighting(RavenFragmentInput input, float3 albedo)
{
	const MaterialData material = RavenMaterials[input.Material];
	RavenSurface surface;
	surface.BaseColor = albedo;
	surface.Alpha = 1.0;
	surface.Metallic = material.Surface.x;
	surface.Roughness = material.Surface.y;
	surface.Occlusion = 1.0;
	surface.Normal = normalize(input.Normal);
	surface.Emissive = material.Emissive.rgb * material.Emissive.w;
	return RavenShade(input, surface);
}

#endif
