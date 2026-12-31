// The tracer contract (docs/GlobalIlluminationDesign.md, GI-G step 5): every ray GI sends through the scene goes through
// these functions, the probes' rays, the reflections' and the shadow rays both light their hits with. Today the voxel
// copy's walk answers them (Raven/Voxels.hlsli). Another tracer, such as a hardware ray query (GI-G step 8), replaces
// their bodies and nothing that calls them, and is kept only if it gives the same image (GI-G decision 4): so a hit's
// material is read from the voxel copy whatever found it. Engine-internal: include after the frame uniform
// (RavenFrameData).
#ifndef RAVEN_SCENE_TRACE_HLSLI
#define RAVEN_SCENE_TRACE_HLSLI

#include "Voxels.hlsli"

// A ray into the scene.
struct RavenSceneRay
{
	float3 Origin;
	// Unit length.
	float3 Direction;
	// Metres the ray may go.
	float Limit;
	// A cone of this many metres across per metre along it, which needs no finer detail than its width (G5b); 0 for a ray
	// of no width.
	float Spread;
	// The plane of the surface the ray leaves (its normal, and the plane's distance along it), and how far its start
	// cleared that surface, in metres: surfaces coarser than that near the start are its own and do not stop it (G5b,
	// "Loading light, the level line and the probes' patches"). Own 0 and OwnSize past every voxel for no surface.
	float4 Own;
	float OwnSize;
};

// A thin ray from no surface.
RavenSceneRay RavenSceneRayFrom(float3 origin, float3 direction, float limit)
{
	RavenSceneRay ray;
	ray.Origin = origin;
	ray.Direction = direction;
	ray.Limit = limit;
	ray.Spread = 0.0;
	ray.Own = 0.0;
	ray.OwnSize = 1.0e9;
	return ray;
}

// What a ray found.
struct RavenSceneHit
{
	// It met a surface within its limit.
	bool Hit;
	// It started inside geometry and hit at once, at Distance 0: a back face, for a tracer of triangles.
	bool Inside;
	// Metres along the ray; its limit where it met nothing.
	float Distance;
	// The surface's normal toward the ray where known, against the ray where not (a ray that started inside).
	float3 Normal;
	// Where the surface's material lies in the voxel copy (RavenSceneAlbedo): another tracer fills these from its hit's
	// position, so the material does not depend on the tracer.
	uint Level;
	int3 Cell;
};

// The first surface along a ray.
RavenSceneHit RavenTraceScene(RavenSceneRay ray)
{
	const RavenVoxelHit voxel = RavenTraceVoxelCone(ray.Origin, ray.Direction, ray.Limit, RavenFrameData.VoxelLevels,
		ray.Spread, ray.Own, ray.OwnSize);
	RavenSceneHit hit;
	hit.Hit = voxel.Hit;
	hit.Inside = voxel.Inside;
	hit.Distance = voxel.Distance;
	hit.Normal = voxel.Normal;
	hit.Level = voxel.Level;
	hit.Cell = voxel.Cell;
	return hit;
}

// Whether anything lies along a ray within limit metres: a shadow ray's question.
bool RavenSceneBlocked(float3 origin, float3 direction, float limit)
{
	return RavenTraceScene(RavenSceneRayFrom(origin, direction, limit)).Hit;
}

// The hit surface's colour and the light it emits.
float3 RavenSceneAlbedo(RavenSceneHit hit)
{
	return RavenLoadVoxel(hit.Level, hit.Cell).rgb;
}

float3 RavenSceneEmission(RavenSceneHit hit)
{
	return RavenLoadVoxelEmission(hit.Level, hit.Cell);
}

// How coarse the hit surface is, in metres: the size of what holds it, by which callers move off it before a further
// ray, so that ray does not find the same surface at once.
float RavenSceneSurfaceSize(RavenSceneHit hit)
{
	return RavenFrameData.VoxelLevels[hit.Level].w;
}

#endif
