// Glossy reflections (docs/GlobalIlluminationDesign.md, GI-C (b), G5), at ambient occlusion's reduced size
// (ReducedSurface.hlsli). From each texel's surface one ray walks the voxel copy along the view's mirror direction about
// the surface's normal, turned a little each frame so that TAA blends the voxels' steps. In rgb, the light the ray brings
// back from what it hits, black where it hits nothing; in alpha, 1 where it left the copy, so the scene pass adds the sky
// along its own reflected direction and at the surface's roughness. The scene pass gives rough surfaces the probes' light
// instead.
//
// Their hits are lit as SurfaceLight.hlsli says; past the ray's reach the light ahead is the probes', less their sky,
// which the scene pass adds in its own direction.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;
// The frame's local lights: those reaching the view, then those reaching only the probe grids (G4).
[[vk::binding(1, 1)]] StructuredBuffer<RavenLightData> RavenLights;
[[vk::binding(0, 2)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> Output;

#include "Raven/SceneTrace.hlsli"
#include "Raven/Probes.hlsli"
#include "VoxelLight.hlsli"
#include "ReducedSurface.hlsli"
#include "Shadows.hlsli"
#include "SurfaceLight.hlsli"

// How far, in radians, a ray may turn from the mirror direction: about a finest voxel seen from 3 m.
static const float Spread = 0.08;

// A point in the unit disc from a texel and a frame count, by an integer hash (Wang's).
float2 DiscPoint(uint2 texel, uint frame)
{
	const uint hash = SurfaceHash(texel.x * 1973u + texel.y * 9277u + frame * 26699u);
	const float angle = float(hash & 0xffffu) * (2.0 * RavenPi / 65536.0);
	const float radius = sqrt(float(hash >> 16) / 65536.0);
	return radius * float2(cos(angle), sin(angle));
}

// Whether a texel's surface may need a reflection: the previous frame's image shows a surface smooth enough to show one
// (its alpha, RavenOutput) at or beside the texel's place, a texel away on each side, since the scene pass blends the
// texels around a pixel. True where that frame shows none of it.
bool NeedsReflection(float3 position, int block)
{
	if (Constants.Previous == 0u)
		return true;
	const float4 previous = PreviousClipOf(position);
	if (previous.w <= 0.0 || any(abs(previous.xy) >= previous.w))
		return true;
	const int2 size = int2(Constants.Width, Constants.Height);
	const int2 pixel = int2((previous.xy / previous.w * 0.5 + 0.5) * float2(size));
	float smoothest = 1.0;
	[unroll]
	for (int y = -1; y <= 1; ++y)
		[unroll]
		for (int x = -1; x <= 1; ++x)
			smoothest = min(smoothest,
				RavenTextures[Constants.Previous].Load(int3(clamp(pixel + int2(x, y) * block, 0, size - 1), 0)).a);
	return smoothest < RAVEN_REFLECTION_ROUGH_END;
}

// The stretch of a ray that the voxel walk skips, from its surface until it is a voxel and a half above it, checked
// against the depth prepass (docs/GlobalIlluminationDesign.md, section 11, "The reflections' contacts"). Where a surface
// the view shows lies across it, such as a ramp's underside just above the floor it leans on, the walk would start
// beyond that surface and see the sky or the surface's lit top. A point on the stretch is blocked where the view shows a
// surface in front of it by more than a tenth of a voxel and less than two: nearer is the surface's own depth, farther
// is something in front that the ray passes behind.
struct Contact
{
	bool Blocked;
	// Along the ray.
	float Distance;
	// The surface the view shows there, and whether it faces the ray, so that the ray meets that face (a wall beside a
	// floor) and not the back of what the view shows (the underside below a ramp's top).
	float3 Seen;
	bool Facing;
};

static const uint ContactSteps = 3u;

Contact ContactAlong(float3 start, float3 direction, float rise, float3 origin, float voxel)
{
	Contact contact;
	contact.Blocked = false;
	contact.Distance = 0.0;
	contact.Seen = 0.0;
	contact.Facing = false;
	const float stretch = min(1.5 * voxel / max(rise, 1.0e-3), 4.0 * voxel);
	// Points on a line stay on it in clip space, so the steps interpolate the stretch's two ends there.
	const float4 near = ClipOf(start);
	const float4 far = ClipOf(start + direction * stretch);
	for (uint step = 1u; step <= ContactSteps + 1u; ++step)
	{
		// The last point is where the walk starts, a voxel and a half along the normal.
		const bool walkStart = step > ContactSteps;
		const float t = stretch * float(min(step, ContactSteps)) / float(ContactSteps);
		const float4 clip = walkStart ? ClipOf(origin) : lerp(near, far, float(step) / float(ContactSteps));
		if (clip.w <= 0.0 || any(abs(clip.xy) >= clip.w))
			continue;
		const int2 pixel = int2((clip.xy / clip.w * 0.5 + 0.5) * float2(Constants.Width, Constants.Height));
		const float depth = DepthAt(pixel);
		// Reverse Z: only a greater depth is in front of the point; most points, in open air, stop here.
		if (depth <= clip.z / clip.w)
			continue;
		const float3 position = walkStart ? origin : start + direction * t;
		const float3 seen = WorldAt(pixel, depth);
		const float3 camera = RavenSeenFrom(RavenFrameData, position);
		const float behind = distance(position, camera) - distance(seen, camera);
		if (behind > 0.1 * voxel && behind < 2.0 * voxel)
		{
			const float3 normal =
				cross(SurfaceStep(pixel, int2(1, 0), depth, seen), SurfaceStep(pixel, int2(0, 1), depth, seen));
			const float sign = dot(normal, camera - seen) < 0.0 ? -1.0 : 1.0;
			contact.Blocked = true;
			contact.Distance = t;
			contact.Seen = seen;
			contact.Facing = dot(normal, normal) > 1.0e-20 && sign * dot(normal, direction) < 0.0;
			return contact;
		}
	}
	return contact;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	uint2 size;
	Output.GetDimensions(size.x, size.y);
	if (any(id.xy >= size))
		return;
	const int block = ReducedBlock(size.x);
	const ReducedSurface surface = ReducedSurfaceAt(int2(id.xy), block);
	// A surface outside the copy sees only the sky, and a rough one needs nothing traced; one ray's start is the voxel in
	// front of its surface's, so it does not hit its own: the middle of that voxel, a voxel and a half along the normal.
	// A face on a voxel boundary (a floor on a whole metre) also covers the voxel above it, so a start one voxel out
	// would sit on that voxel's face, and the rounding of the jittered depth would put it inside in some of TAA's
	// positions and outside in others, a flicker in eight-frame cycles (docs/GlobalIlluminationDesign.md, section 11,
	// "The reflections' start").
	const float voxel = surface.Found && NeedsReflection(surface.Position, block) ?
		RavenVoxelSizeAt(surface.Position, RavenFrameData.VoxelLevels) : 0.0;
	if (voxel <= 0.0)
	{
		Output[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
		return;
	}
	const float3 mirror = reflect(-surface.ToViewer, surface.Normal);
	const float3 side = normalize(cross(mirror, abs(mirror.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
	const float2 turn = DiscPoint(id.xy, Constants.Frame) * Spread;
	const float3 direction = normalize(mirror + side * turn.x + cross(mirror, side) * turn.y);
	const float3 origin = surface.Position + surface.Normal * (1.5 * voxel);
	const float rise = dot(direction, surface.Normal);
	// Blocked before the walk starts: a face toward the ray shows its light in the previous frame's image, as hits the
	// view shows do; the back of what the view shows takes the probes' light there, as past the ray's reach.
	const Contact contact = ContactAlong(surface.Position, direction, rise, origin, voxel);
	if (contact.Blocked)
	{
		float3 seenLight;
		if (contact.Facing && SeenLight(contact.Seen, voxel, direction, seenLight))
			Output[id.xy] = float4(seenLight, 0.0);
		else
			Output[id.xy] = FarLight(surface.Position + direction * contact.Distance, direction);
		return;
	}
	// The cone grows no faster than the ray rises from its surface, or a coarser voxel around a grazing ray would hold
	// the surface it left (G5b).
	RavenSceneRay ray = RavenSceneRayFrom(origin, direction, Reach);
	ray.Spread = min(Spread, 0.5 * rise);
	ray.Own = float4(surface.Normal, dot(surface.Normal, surface.Position));
	ray.OwnSize = voxel;
	const RavenSceneHit hit = RavenTraceScene(ray);
	if (!hit.Hit)
	{
		// Out of the copy, the sky; still inside it, the probes' light ahead.
		const float3 end = origin + direction * Reach;
		Output[id.xy] = RavenVoxelSizeAt(end, RavenFrameData.VoxelLevels) > 0.0 ? FarLight(end, direction) :
			float4(0.0, 0.0, 0.0, 1.0);
		return;
	}
	// A start in a covered voxel takes the light the grids give the surface, as the screen probes' rays do (GI-G step 6).
	if (hit.Inside)
	{
		Output[id.xy] = WithoutSky(RavenProbeOrSkyIrradiance(surface.Position, surface.Normal, surface.ToViewer),
			surface.Normal);
		return;
	}
	float3 light;
	if (!SeenLight(origin + direction * hit.Distance, RavenSceneSurfaceSize(hit), direction, light))
		light = UnseenLight(origin, direction, hit);
	Output[id.xy] = float4(LimitLight(light), 0.0);
}
