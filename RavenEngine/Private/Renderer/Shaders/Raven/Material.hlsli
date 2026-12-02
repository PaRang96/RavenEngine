// Engine interface for lit fragment shaders, version 3 (docs/RenderingContentDesign.md, B0
// contract 1; docs/GpuDrivenDesign.md, G4; docs/VisualQualityDesign.md, V2). Version 3 adds the
// tangent, the physically based surface (RavenGetSurface, RavenShade) and real-world light units; the
// light inputs of version 2 are gone, since lighting reads the frame uniform.
//
// Write lit fragment shaders against these declarations and functions; editing this file
// reloads every watched lit shader. Declaring the same bindings and inputs directly is an
// advanced path whose layout may change between engine versions. A shader may read any subset of
// the inputs and resources.
//
// Stable for game shaders: RavenFragmentInput, RavenSurface, RavenSceneOutput, RavenGetSurface, RavenShade,
// RavenOutput, RavenClipAlpha, the material texture and value functions, the vertex offset hook, and RavenSunShadow
// for shaders that light their own way. Everything else, including the internal Shadows.hlsli and LocalLights.hlsli
// it includes, is the engine's lighting and may change with any step.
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

#include "Shadows.hlsli"
#include "LocalLights.hlsli"
#include "Fog.hlsli"

// A shaded color seen through the scene's height fog (docs/VisualQualityDesign.md, V7), from the camera to this surface.
float3 RavenFogSurface(RavenFragmentInput input, float3 color)
{
	const float3 toSurface = input.WorldPosition - RavenFrameData.CameraPosition.xyz;
	const float distance = length(toSurface);
	return RavenApplyFog(RavenFrameData, color, RavenFrameData.CameraPosition.xyz, toSurface / max(distance, 1.0e-4),
		distance);
}

// The ambient occlusion this pixel receives (docs/VisualQualityDesign.md, V7), 0 closed to 1 open: the half-resolution
// image upsampled by depth, so a near surface's occlusion does not spill onto the far one beside it. 1 where there is
// none (views without the depth prepass, transparent surfaces drawn after it).
float RavenAmbientOcclusion(RavenFragmentInput input)
{
	const uint element = asuint(RavenFrameData.AmbientOcclusion.x);
	if (element == 0u)
		return 1.0;
	const float depth = RavenViewDepth(input.WorldPosition);
	const float2 size = RavenFrameData.AmbientOcclusion.zw;
	// The half-resolution texels around this pixel, and how far between them it sits.
	const float2 position = input.Position.xy * 0.5 - 0.5;
	const float2 base = floor(position);
	const float2 f = position - base;
	float sum = 0.0;
	float weights = 0.0;
	[unroll]
	for (uint corner = 0; corner < 4; ++corner)
	{
		const float2 offset = float2(corner & 1u, corner >> 1u);
		const int2 texel = int2(clamp(base + offset, 0.0, size - 1.0));
		const float2 value = RavenTextures[NonUniformResourceIndex(element)].Load(int3(texel, 0)).xy;
		const float2 bilinear = lerp(1.0 - f, f, offset);
		const float weight = bilinear.x * bilinear.y * exp(-abs(value.y - depth) / (0.05 * depth)) + 1.0e-4;
		sum += value.x * weight;
		weights += weight;
	}
	return sum / weights;
}

// The surface lit by the sun and the sky in real-world units and exposed by the camera
// (docs/VisualQualityDesign.md, V-D), with the sun's cascaded shadow (T8), the sky's reflections and diffuse
// light (V4), the local lights (V6), ambient occlusion and height fog (V7): GGX specular with height-correlated Smith visibility and Schlick
// Fresnel, Lambert diffuse, and multiple-scattering energy compensation, so rough metals do not darken.
// Unlit materials return their base color as it should appear on screen, without exposure.
float3 RavenShade(RavenFragmentInput input, RavenSurface surface)
{
	const MaterialData material = RavenMaterials[input.Material];
	if ((material.Flags & RAVEN_MATERIAL_LIT) == 0)
		return RavenFogSurface(input, surface.BaseColor);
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
	// Ambient light reaches less of a surface in creases and corners: the material's own occlusion or the screen's,
	// whichever darkens more (V7), and for reflections the specular occlusion of Lagarde and de Rousiers 2014. Direct
	// light from the sun and local lights has its shadows instead.
	const float ambient = min(surface.Occlusion, RavenAmbientOcclusion(input));
	const float specularOcclusion = saturate(pow(nov + ambient, exp2(-16.0 * roughness - 1.0)) - 1.0 + ambient);
	float3 sky;
	if (reflections != 0)
	{
		// Reflections from the level whose roughness matches the surface's, diffuse light from the normal.
		const float levels = float(asuint(RavenFrameData.Environment.w));
		const float3 reflected = RavenSampleSky(reflections, reflect(-v, n), roughness * (levels - 1.0));
		const float3 diffuse = RavenSampleSky(asuint(RavenFrameData.Environment.y), n, 0.0);
		sky = diffuseColor * diffuse * ambient + reflected * (f0 * environment.x + environment.y) * energy * specularOcclusion;
	}
	else
		sky = (diffuseColor * ambient + (f0 * environment.x + environment.y) * energy * specularOcclusion) *
			RavenFrameData.SkyLuminance.rgb;
	const float3 local = RavenLocalLights(input, surface, v, roughness, f0, diffuseColor, energy);
	float3 color = (sun + sky + local + surface.Emissive) * RavenFrameData.Exposure.x;
	// live-check: the shaded result (scripts/Test-Windows3DLive.py inserts a tint after this line)
	color = RavenFogSurface(input, color);
	if (asuint(RavenFrameData.Debug.x) == 1u)
		color *= RavenShadowCascadeTint(input.WorldPosition);
	// The ambient occlusion view shows the occlusion itself, unexposed (T14).
	if (asuint(RavenFrameData.Debug.x) == 2u)
		color = ambient;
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
