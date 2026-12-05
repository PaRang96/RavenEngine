// The passes that build the environment maps (docs/VisualQualityDesign.md, V4): their push constants and the
// sky they read, a photograph or the computed sky, turned, scaled to cd/m² and with its sun left out.
#ifndef RAVEN_ENVIRONMENT_PASS_HLSLI
#define RAVEN_ENVIRONMENT_PASS_HLSLI

#include "Environment.hlsli"
#include "Raven/Common.hlsli"

struct EnvironmentConstants
{
	// xyz: toward the sun; w: its illuminance above the atmosphere, in lux.
	float4 Sun;
	// rgb: the sun's color at luminance 1.
	float4 SunColor;
	// x: the source's bindless element (asuint); y: its scale to cd/m²; z: the luminance above which a texel is
	// the sun, in cd/m², 0 for none; w: the roughness being built.
	float4 Source;
	// x, y: cosine and sine of the turn from world azimuth to the source's; z: samples per texel.
	float4 Rotation;
	// xy: the target's size in texels.
	float4 Target;
};
[[vk::push_constant]] EnvironmentConstants Constants;

// The source in a world direction, at a level of detail.
float3 SampleSource(float3 direction, float lod)
{
	const float c = Constants.Rotation.x;
	const float s = Constants.Rotation.y;
	const float3 turned = float3(c * direction.x - s * direction.y, s * direction.x + c * direction.y, direction.z);
	float3 value = RavenSampleEquirect(asuint(Constants.Source.x), turned, lod) * Constants.Source.y;
	const float cap = Constants.Source.z;
	const float luminance = RavenLuminance(value);
	if (cap > 0.0 && luminance > cap)
		value *= cap / luminance;
	return value;
}

// The source's size and mip count.
void SourceSize(out float width, out float height, out float levels)
{
	uint w;
	uint h;
	uint l;
	RavenTextures[NonUniformResourceIndex(asuint(Constants.Source.x))].GetDimensions(0, w, h, l);
	width = w;
	height = h;
	levels = l;
}

#endif
