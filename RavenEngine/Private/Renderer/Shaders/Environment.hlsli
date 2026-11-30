// The sky and the lighting it gives (docs/VisualQualityDesign.md, V4): shared by the passes that build the
// environment maps and the pass that draws the sky behind the scene. Directions are in world space, Z up.
#ifndef RAVEN_ENVIRONMENT_HLSLI
#define RAVEN_ENVIRONMENT_HLSLI

#include "Raven/Bindless.hlsli"

static const float EnvironmentPi = 3.14159265;

// Equirectangular texture coordinates of a direction: u = 0.5 looks along +X, azimuth grows toward +Y as u
// decreases, v = 0 is the zenith (Raven/Renderer/SkyImage.hpp).
float2 EnvironmentUv(float3 direction)
{
	const float azimuth = atan2(direction.y, direction.x);
	return float2(0.5 - azimuth / (2.0 * EnvironmentPi), acos(clamp(direction.z, -1.0, 1.0)) / EnvironmentPi);
}

float3 EnvironmentDirection(float2 uv)
{
	const float azimuth = (0.5 - uv.x) * 2.0 * EnvironmentPi;
	const float zenith = uv.y * EnvironmentPi;
	return float3(cos(azimuth) * sin(zenith), sin(azimuth) * sin(zenith), cos(zenith));
}

// An equirectangular image at a direction and level of detail. The repeating sampler wraps the seam; v stays
// half a texel inside the poles, so they do not blend with the opposite pole.
float3 SampleEquirect(uint element, float3 direction, float lod)
{
	float2 uv = EnvironmentUv(direction);
	uint width;
	uint height;
	uint levels;
	RavenTextures[NonUniformResourceIndex(element)].GetDimensions(0, width, height, levels);
	const float rows = max(float(height) * exp2(-lod), 1.0);
	uv.y = clamp(uv.y, 0.5 / rows, 1.0 - 0.5 / rows);
	return RavenTextures[NonUniformResourceIndex(element)].SampleLevel(RavenSamplers[1], uv, lod).rgb;
}

// ---- A clear atmosphere (single scattering by air molecules and haze), for an observer at the ground.

static const float AtmosphereGround = 6360.0e3;
static const float AtmosphereTop = 6420.0e3;
static const float3 AtmosphereRayleigh = float3(5.802e-6, 13.558e-6, 33.1e-6);
static const float AtmosphereMieScattering = 3.996e-6;
static const float AtmosphereMieExtinction = 4.40e-6;
static const float AtmosphereRayleighHeight = 8000.0;
static const float AtmosphereMieHeight = 1200.0;
static const float AtmosphereMieG = 0.8;
static const float AtmosphereGroundAlbedo = 0.25;

// Distance along a ray from origin to the sphere of the given radius, or -1 when it misses; origin is inside.
float AtmosphereExit(float3 origin, float3 direction, float radius)
{
	const float b = dot(origin, direction);
	const float c = dot(origin, origin) - radius * radius;
	const float discriminant = b * b - c;
	return discriminant < 0.0 ? -1.0 : -b + sqrt(discriminant);
}

// Distance to the ground below, or -1 when the ray rises past it.
float AtmosphereGroundHit(float3 origin, float3 direction)
{
	const float b = dot(origin, direction);
	const float c = dot(origin, origin) - AtmosphereGround * AtmosphereGround;
	const float discriminant = b * b - c;
	if (discriminant < 0.0 || b > 0.0)
		return -1.0;
	return -b - sqrt(discriminant);
}

float3 AtmosphereExtinction(float rayleighDepth, float mieDepth)
{
	return exp(-(AtmosphereRayleigh * rayleighDepth + AtmosphereMieExtinction * mieDepth));
}

// The light that reaches a point from the sun: zero in the planet's shadow.
float3 AtmosphereSunTransmittance(float3 position, float3 sun)
{
	if (AtmosphereGroundHit(position, sun) > 0.0)
		return 0.0;
	const float rayLength = AtmosphereExit(position, sun, AtmosphereTop);
	const int steps = 8;
	const float step = rayLength / steps;
	float rayleigh = 0.0;
	float mie = 0.0;
	for (int i = 0; i < steps; ++i)
	{
		const float height = max(length(position + sun * ((i + 0.5) * step)) - AtmosphereGround, 0.0);
		rayleigh += exp(-height / AtmosphereRayleighHeight) * step;
		mie += exp(-height / AtmosphereMieHeight) * step;
	}
	return AtmosphereExtinction(rayleigh, mie);
}

// Sky radiance in a direction for a sun of illuminance 1 above the atmosphere: multiply by the sun's
// illuminance in lux for cd/m². Below the horizon, the ground lit by the sun through the air.
float3 AtmosphereRadiance(float3 direction, float3 sun)
{
	const float3 origin = float3(0.0, 0.0, AtmosphereGround + 2.0);
	const float groundHit = AtmosphereGroundHit(origin, direction);
	const float rayLength = groundHit > 0.0 ? groundHit : AtmosphereExit(origin, direction, AtmosphereTop);
	const int steps = 16;
	const float step = rayLength / steps;
	const float mu = dot(direction, sun);
	const float rayleighPhase = 3.0 / (16.0 * EnvironmentPi) * (1.0 + mu * mu);
	const float g2 = AtmosphereMieG * AtmosphereMieG;
	const float miePhase = 3.0 / (8.0 * EnvironmentPi) * (1.0 - g2) * (1.0 + mu * mu) /
		((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * AtmosphereMieG * mu, 1.0e-4), 1.5));
	float rayleighDepth = 0.0;
	float mieDepth = 0.0;
	float3 radiance = 0.0;
	for (int i = 0; i < steps; ++i)
	{
		const float3 position = origin + direction * ((i + 0.5) * step);
		const float height = max(length(position) - AtmosphereGround, 0.0);
		const float rayleighDensity = exp(-height / AtmosphereRayleighHeight) * step;
		const float mieDensity = exp(-height / AtmosphereMieHeight) * step;
		rayleighDepth += rayleighDensity;
		mieDepth += mieDensity;
		const float3 toViewer = AtmosphereExtinction(rayleighDepth, mieDepth);
		radiance += toViewer * AtmosphereSunTransmittance(position, sun) *
			(AtmosphereRayleigh * rayleighDensity * rayleighPhase + AtmosphereMieScattering * mieDensity * miePhase);
	}
	if (groundHit > 0.0)
	{
		const float3 ground = origin + direction * groundHit;
		const float3 up = normalize(ground);
		radiance += AtmosphereExtinction(rayleighDepth, mieDepth) * AtmosphereSunTransmittance(ground + up, sun) *
			saturate(dot(up, sun)) * AtmosphereGroundAlbedo / EnvironmentPi;
	}
	return radiance;
}

// The sun's light through the air at the ground, for a sun of illuminance 1 above the atmosphere.
float3 AtmosphereGroundSun(float3 sun)
{
	return AtmosphereSunTransmittance(float3(0.0, 0.0, AtmosphereGround + 2.0), sun);
}

// ---- Prefiltering.

float2 Hammersley(uint index, uint count)
{
	uint bits = reversebits(index);
	return float2((index + 0.5) / count, float(bits) * 2.3283064365386963e-10);
}

// A half vector around normal, distributed like GGX with roughness alpha (squared perceptual roughness).
float3 ImportanceSampleGgx(float2 xi, float alpha, float3 normal)
{
	const float phi = 2.0 * EnvironmentPi * xi.x;
	const float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
	const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
	const float3 h = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
	const float3 upVector = abs(normal.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
	const float3 tangent = normalize(cross(upVector, normal));
	const float3 bitangent = cross(normal, tangent);
	return tangent * h.x + bitangent * h.y + normal * h.z;
}

float EnvironmentGgx(float noh, float alpha)
{
	const float a2 = alpha * alpha;
	const float d = noh * noh * (a2 - 1.0) + 1.0;
	return a2 / (EnvironmentPi * d * d);
}

#endif
