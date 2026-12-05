// Height fog (docs/VisualQualityDesign.md, V7): fog whose density falls off exponentially above a base height, lit by
// the sun (scattered forward, Henyey-Greenstein) and by the sky, and applied where each surface and the sky are
// shaded, so blended surfaces get the fog of their own distance. The density integral along a ray has a closed form
// for this profile (as in Unreal's and Frostbite's exponential height fog), so no ray marching is needed.
// Engine-internal: shaders that include it declare the frame uniform; it is not part of the material contract.
#ifndef RAVEN_FOG_HLSLI
#define RAVEN_FOG_HLSLI

#include "Raven/Frame.hlsli"

// Metres of fog a ray toward the sky passes through: far enough that a level ray is fully fogged and a rising
// one has left the fog.
static const float RavenFogSkyDistance = 100000.0;
// The most a ray's height change can scale the integral by, so looking far down from high above stays finite.
static const float RavenFogMaxClimb = 60.0;

// The Henyey-Greenstein phase function: how much light from a direction at this cosine to the view ray scatters
// toward the viewer, per steradian. g 0 scatters evenly; larger g brightens the fog around the sun.
float RavenFogPhase(float cosine, float g)
{
	const float g2 = g * g;
	return (1.0 - g2) / (4.0 * 3.14159265 * pow(max(1.0 + g2 - 2.0 * g * cosine, 1.0e-4), 1.5));
}

// The fog's optical depth along distance metres of a ray from origin in unit direction.
float RavenFogOpticalDepth(RavenFrameRecord frame, float3 origin, float3 direction, float distance)
{
	const float falloff = frame.Fog.y;
	const float start = frame.Fog.x * exp(-falloff * (origin.z - frame.Fog.z));
	// The density changes by exp(-climb) along the ray; its mean over the ray is (1 - exp(-climb)) / climb.
	const float climb = max(falloff * direction.z * distance, -RavenFogMaxClimb);
	const float mean = abs(climb) > 1.0e-4 ? (1.0 - exp(-climb)) / climb : 1.0 - 0.5 * climb;
	return start * distance * mean;
}

// An exposed color seen through the fog: dimmed by what the fog absorbs and scatters away, and joined by the light
// the fog scatters toward the viewer.
float3 RavenApplyFog(RavenFrameRecord frame, float3 color, float3 origin, float3 direction, float distance)
{
	if (frame.Fog.x <= 0.0)
		return color;
	const float transmittance = exp(-RavenFogOpticalDepth(frame, origin, direction, distance));
	const float phase = RavenFogPhase(dot(direction, -frame.SunDirection.xyz), frame.Fog.w);
	// The sky lights the fog from above, about half the sphere around each droplet.
	const float3 light = frame.FogColor.rgb * (frame.SunIlluminance.rgb * phase + frame.SkyLuminance.rgb * 0.5);
	return color * transmittance + light * frame.Exposure.x * (1.0 - transmittance);
}

#endif
