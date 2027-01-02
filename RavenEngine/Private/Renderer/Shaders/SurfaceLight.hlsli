// The light a ray traced from the view's surfaces brings back (docs/GlobalIlluminationDesign.md, G5, GI-G step 6), for
// the passes that trace them: the reflections and the screen-probe gather. Include after ReducedSurface.hlsli, the
// tracer (SceneTrace.hlsli), the probes, VoxelLight.hlsli and Shadows.hlsli.
//
// Where the hit is a surface the view shows, its light is the previous frame's lit image there, which has every light,
// shadow and material detail. Elsewhere it is lit as the probes' rays light theirs (VoxelLight.hlsli), with two savings:
// no local lights, whose walks, one per light, cost Hall 12 ms on the M1 Pro, while the probes still carry their bounce;
// and the sun's shadow cascades where they cover the hit, before a walk toward the sun. A ray goes at most Reach metres:
// past that, the light ahead is the probes' there. Rays that went on through open air cost Overlook 3 ms.
#ifndef RAVEN_SURFACE_LIGHT_HLSLI
#define RAVEN_SURFACE_LIGHT_HLSLI

// Metres a ray walks the voxel copy.
static const float Reach = 16.0;
// The brightest light a ray brings back, in times the exposed white: one ray a texel cannot average a lamp thousands
// of times brighter than its surroundings, and its rare hits showed as flickering specks.
static const float Brightest = 4.0;

// Light held to Brightest.
float3 LimitLight(float3 light)
{
	const float brightest = max(light.r, max(light.g, light.b));
	return light * min(1.0, Brightest / max(RavenFrameData.Exposure.x * brightest, 1.0e-6));
}

// The previous frame's lit image at a place the previous view showed, unexposed; false outside that view or without
// the image.
bool PreviousLight(float3 position, out float3 light)
{
	light = 0.0;
	if (Constants.Previous == 0u)
		return false;
	const float4 previous = PreviousClipOf(position);
	if (previous.w <= 0.0 || any(abs(previous.xy) >= previous.w))
		return false;
	// The image is exposed; the exposure barely moves between frames.
	light = RavenTextures[Constants.Previous].SampleLevel(RavenSamplers[0], previous.xy / previous.w * 0.5 + 0.5, 0.0).rgb /
		RavenFrameData.Exposure.x;
	return true;
}

// The light the previous frame's image shows at a hit, where the depth shows the hit's surface at its place this frame
// (within a voxel and a half), that surface faces the ray, and the place was in the previous view; false elsewhere. A
// surface seen from its other side, such as a box's lit top above the side the ray meets, is not the hit's.
bool SeenLight(float3 position, float voxel, float3 direction, out float3 light)
{
	light = 0.0;
	if (Constants.Previous == 0u)
		return false;
	const float4 clip = ClipOf(position);
	if (clip.w <= 0.0 || any(abs(clip.xy) >= clip.w))
		return false;
	const int2 pixel = int2((clip.xy / clip.w * 0.5 + 0.5) * float2(Constants.Width, Constants.Height));
	const float depth = DepthAt(pixel);
	const float3 camera = RavenSeenFrom(RavenFrameData, position);
	if (depth == 0.0)
		return false;
	const float3 seen = WorldAt(pixel, depth);
	if (abs(distance(seen, camera) - distance(position, camera)) > 1.5 * voxel)
		return false;
	const float3 normal = cross(SurfaceStep(pixel, int2(1, 0), depth, seen), SurfaceStep(pixel, int2(0, 1), depth, seen));
	const float side = dot(normal, camera - seen) < 0.0 ? -1.0 : 1.0;
	if (side * dot(normal, direction) >= 0.0)
		return false;
	return PreviousLight(position, light);
}

// Whether the sun reaches a voxel face (G5): through the shadow cascade that covers it, or a walk toward the sun where
// none does.
bool SunReaches(float3 surface, float3 n, float size)
{
	const float viewDepth = RavenViewDepth(surface);
	const uint cascade = RavenShadowCascadeAt(viewDepth);
	if (viewDepth > 0.0 && cascade < asuint(RavenFrameData.Shadow.y))
	{
		const float lit = RavenShadowCascade(cascade, surface + n * size);
		if (lit >= 0.0)
			return lit > 0.5;
	}
	return RavenVoxelSunReaches(surface, n, size);
}

// The light leaving a hit surface that the view does not show, back along the ray.
float3 UnseenLight(float3 origin, float3 direction, RavenSceneHit hit)
{
	const float3 surface = origin + direction * hit.Distance;
	const float size = RavenSceneSurfaceSize(hit);
	const float facing = saturate(dot(hit.Normal, -RavenFrameData.SunDirection.xyz));
	float3 light = RavenProbeIrradiance(surface, hit.Normal, -direction).Irradiance;
	if (facing > 0.0 && SunReaches(surface, hit.Normal, size))
		light += RavenFrameData.SunIlluminance.rgb * facing / RavenPi;
	return RavenSceneAlbedo(hit) * light + RavenSceneEmission(hit);
}

// Past the ray's reach, inside the copy: the light ahead, as the probes there hold it for a surface facing along the
// ray (the sky's where they hold none), in rgb, and the sky's share of it in alpha.
float4 AheadLight(float3 position, float3 direction)
{
	return RavenProbeOrSkyIrradiance(position, direction, -direction);
}

// Light less its sky's share along direction, which stays in alpha for the reflections' scene pass to add in its own
// direction.
float4 WithoutSky(float4 light, float3 direction)
{
	return float4(max(light.rgb - RavenSkyDiffuse(direction) * light.a, 0.0), light.a);
}

// The light ahead, less the sky's share.
float4 FarLight(float3 position, float3 direction)
{
	return WithoutSky(AheadLight(position, direction), direction);
}

#endif
