// The screen probes' rays (docs/GlobalIlluminationDesign.md, GI-G step 6, ScreenProbes.hlsli): one group per probe,
// one thread per ray. Each group places its probe on a surface its tile shows, at a pixel picked anew each frame, then
// sends ScreenProbeRays rays over the hemisphere above it, spread evenly and turned each frame. A ray first walks this
// frame's depth for ScreenReach metres, which holds what the voxel copy leaves out, such as units and detail finer than
// a voxel, and takes the previous frame's light where it meets a surface there. A ray that meets none there goes on
// through the voxel copy (SurfaceLight.hlsli), up to Reach metres; past that the probe grids give the light ahead. The
// group folds its rays into the probe's four texels.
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
#include "ScreenProbes.hlsli"

// TurnCells x RiseCells rays, one in each cell of the hemisphere's even split (VulkanProbes::ScreenProbeRays), the
// candidate grid's shape (ScreenProbes.hlsli), since each thread also tests one candidate. 32 rays, not 64: at 16-pixel
// tiles in the battle's high view 64 cost 1.06 ms and 32 cost 0.74, and the filter and the light pass's history average
// them.
static const uint TurnCells = ScreenProbeColumns;
static const uint RiseCells = ScreenProbeRows;
static const uint ScreenProbeRays = ScreenProbeShared;
// Metres a ray walks the depth, in ScreenSteps steps that grow along it.
static const float ScreenReach = 2.0;
static const uint ScreenSteps = 8;
// How far in metres the depth may show a surface in front of a step for the step to be inside it: units' width near the
// camera, more with distance. Past it, the ray passes behind what the depth shows.
static const float Thickness = 0.5;
static const float ThicknessPerMetre = 0.01;
// The least share of its distance a surface must lie behind the depth a step reads, so the depth's own rounding is not
// taken for a surface.
static const float BehindPerMetre = 0.002;
// Metres off its surface a ray starts, more with distance, so its first steps clear the depth of the surface it leaves.
static const float StartLift = 0.01;
static const float StartLiftPerMetre = 0.002;
// Pixels apart the depths that give a probe's normal: as the light pass's texels at half resolution read theirs
// (ReducedSurface.hlsli), so a probe faces as the surfaces it lights.
static const int ProbeNormalStep = 2;
// The least rise a ray's lean across the normal is divided by, so the few grazing rays cannot swing the probe's change
// across its normal.
static const float GrazeRise = 0.25;

groupshared uint ChosenPixel;
groupshared float4 SharedConstant[ScreenProbeRays];
groupshared float3 SharedAlongX[ScreenProbeRays];
groupshared float3 SharedAlongY[ScreenProbeRays];
groupshared float3 SharedAlongZ[ScreenProbeRays];

// Whether a ray from start meets a surface the depth shows within ScreenReach, and where. Points on a line stay on it in
// clip space, so the steps interpolate the walk's two ends there, and a step is inside a surface by how far it lies
// behind it along the view's axis. A ray that meets a surface from behind, such as a unit's far side, stops there and
// takes the light of the side the camera sees: the voxel copy holds no units, so letting it go on would light the ground
// through them.
bool ScreenHit(float3 start, float3 direction, float jitter, out float3 seen)
{
	seen = 0.0;
	const float4 near = ClipOf(start);
	const float4 far = ClipOf(start + direction * ScreenReach);
	const float3 back = float3(RavenFrameData.View[0].z, RavenFrameData.View[1].z, RavenFrameData.View[2].z);
	[loop]
	for (uint step = 0; step < ScreenSteps; ++step)
	{
		const float along = (float(step) + jitter) / float(ScreenSteps);
		const float4 clip = lerp(near, far, along * along);
		if (clip.w <= 0.0 || any(abs(clip.xy) >= clip.w))
			return false;
		const int2 pixel = int2((clip.xy / clip.w * 0.5 + 0.5) * float2(Constants.Width, Constants.Height));
		const float depth = DepthAt(pixel);
		// Reverse Z: only a greater depth is in front of the step.
		if (depth <= clip.z / clip.w)
			continue;
		const float3 surface = WorldAt(pixel, depth);
		const float behind = dot(back, surface - (start + direction * (ScreenReach * along * along)));
		const float toSurface = -(dot(back, surface) + RavenFrameData.View[3].z);
		if (behind > BehindPerMetre * toSurface && behind < Thickness + ThicknessPerMetre * toSurface)
		{
			seen = surface;
			return true;
		}
	}
	return false;
}

// The light a ray from a surface brings back, in rgb, and how much of it is the sky's, in alpha.
float4 RayLight(ReducedSurface surface, float3 direction, float jitter)
{
	// Units and the nearest detail first, where the previous frame shows them lit.
	const float3 start = surface.Position + surface.Normal * (StartLift + StartLiftPerMetre * surface.Distance);
	float3 seen;
	float3 light;
	if (Constants.Previous != 0u && ScreenHit(start, direction, jitter, seen) && PreviousLight(seen, light))
		return float4(LimitLight(light), 0.0);
	const float voxel = RavenVoxelSizeAt(surface.Position, RavenFrameData.VoxelLevels);
	if (voxel <= 0.0)
		return float4(RavenVoxelSky(direction, RavenVoxelSkyBlur), 1.0);
	// The walk starts as the reflections' does, in the middle of the voxel in front of the surface's.
	// It is a line, not a cone, so it keeps to the finest voxels around it: a cone as wide as a ray's share of the
	// hemisphere walked 1 and 2 m voxels from a metre or two out, whose faces lie well outside a 0.25 m wall, and lit
	// the closed test room's inside with the daylight beyond it (216 of 255 with its lights off, against 18 as a line).
	const float3 origin = surface.Position + surface.Normal * (1.5 * voxel);
	RavenSceneRay ray = RavenSceneRayFrom(origin, direction, Reach);
	ray.Own = float4(surface.Normal, dot(surface.Normal, surface.Position));
	ray.OwnSize = voxel;
	const RavenSceneHit hit = RavenTraceScene(ray);
	if (!hit.Hit)
	{
		const float3 end = origin + direction * Reach;
		return RavenVoxelSizeAt(end, RavenFrameData.VoxelLevels) > 0.0 ? AheadLight(end, direction) :
			float4(RavenVoxelSky(direction, RavenVoxelSkyBlur), 1.0);
	}
	// A start in a covered voxel, as within a voxel of a wall's foot, hits at once, and the copy cannot tell which side of
	// the wall it is on. Every ray of the probe starts there, so the probe takes the light the grids give its surface, as
	// the light pass does where no probe covers a texel (GridLight). The hit's light is the wall's far side, and the
	// grids read at the start, or along the ray, reach past the wall too: with those, the closed test room read 18.6,
	// 22.9 and 96 of 255 with its lights off.
	if (hit.Inside)
		return RavenProbeOrSkyIrradiance(surface.Position, surface.Normal, surface.ToViewer);
	if (!SeenLight(origin + direction * hit.Distance, RavenSceneSurfaceSize(hit), direction, light))
		light = UnseenLight(origin, direction, hit);
	return float4(LimitLight(light), 0.0);
}

// Whether the block of 2 x 2 tiles whose first is lead shares one probe: the surface at its centre is close enough to the
// camera that one tile there spans less than ScreenProbeSpacing. Every tile of the block decides the same.
bool SharesProbe(uint2 lead)
{
	const int side = int(Constants.Tile);
	const int2 centre = min(int2(lead) * side + side, int2(Constants.Width, Constants.Height) - 1);
	const float depth = DepthAt(centre);
	return depth != 0.0 && distance(WorldAt(centre, depth), WorldAt(centre + int2(side, 0), depth)) < ScreenProbeSpacing;
}

// The probe's candidate (ScreenProbeCandidate) nearest the pixel its seed wants most that shows a surface: each thread
// tests one. ~0u where they show only the sky.
uint ChooseProbeCell(uint2 corner, uint side, uint seed, uint cell)
{
	if (cell == 0u)
		ChosenPixel = ~0u;
	GroupMemoryBarrierWithGroupSync();
	const int2 candidate = ScreenProbeCandidate(corner, side, seed, cell);
	if (DepthAt(candidate) != 0.0)
	{
		const int2 apart = candidate - int2(corner + ScreenProbeWanted(side, seed));
		// The nearest first, then the lowest cell; the cell in the low bits.
		InterlockedMin(ChosenPixel, (uint(dot(apart, apart)) << ScreenProbeCellBits) | cell);
	}
	GroupMemoryBarrierWithGroupSync();
	return ChosenPixel == ~0u ? ~0u : ChosenPixel & ScreenProbeCellMask;
}

// Writes a probe's texels (ScreenProbes.hlsli), in every tile of its block where the block shares it: thread k writes
// texel k % ScreenProbeTexels of tile k / ScreenProbeTexels.
void WriteProbe(uint2 tile, bool sharing, uint ray, float4 constant, float4 alongX, float3 alongY, float3 alongZ,
	float2 facing)
{
	const uint owner = ray / ScreenProbeTexels;
	if (owner >= (sharing ? 4u : 1u))
		return;
	const uint2 target = tile + uint2(owner & 1u, owner >> 1u);
	if (any(target >= ScreenProbeTiles()))
		return;
	const uint texel = ray % ScreenProbeTexels;
	const float4 texels[ScreenProbeTexels] = { constant, alongX, float4(alongY, facing.x), float4(alongZ, facing.y) };
	Output[int2(target.x * ScreenProbeTexels + texel, target.y)] = texels[texel];
}

[numthreads(ScreenProbeRays, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint ray : SV_GroupIndex)
{
	// Where a block shares its probe, its first tile's group places and traces it for all four.
	const uint2 lead = group.xy & ~1u;
	const bool sharing = SharesProbe(lead);
	if (sharing && any(group.xy != lead))
		return;
	const uint2 tile = group.xy;
	const uint side = sharing ? 2u * Constants.Tile : Constants.Tile;
	const uint seed = ScreenProbeSeed(tile);
	const uint cell = ChooseProbeCell(tile * Constants.Tile, side, seed, ray);
	if (cell == ~0u)
	{
		WriteProbe(tile, sharing, ray, 0.0, float4(0.0, 0.0, 0.0, -1.0), 0.0, 0.0, 0.0);
		return;
	}
	const int2 pixel = ScreenProbeCandidate(tile * Constants.Tile, side, seed, cell);
	const ReducedSurface surface = SurfaceAtPixel(pixel, ProbeNormalStep);

	// The hemisphere split by turn and by the square of how far a ray leans, so each cell holds as much of the light the
	// surface receives (cosine-weighted), each ray at a random place in its cell. Even in solid angle, a quarter of the
	// rays skimmed the surface, each walking the finest voxels its whole way: the battle's close view took 3.25 ms.
	const uint jitters = SurfaceHash(seed ^ (ray * 0x9e3779b9u));
	const float2 random = float2(jitters & 0xFFFFu, jitters >> 16) / 65536.0;
	const float lean = (float(ray / TurnCells) + random.x) / float(RiseCells);
	const float rise = sqrt(1.0 - lean);
	const float across = sqrt(lean);
	const float turn = 2.0 * RavenPi * (float(ray % TurnCells) + random.y) / float(TurnCells);
	const float3 n = surface.Normal;
	const float3 side1 = normalize(cross(n, abs(n.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
	const float3 side2 = cross(n, side1);
	const float3 direction = normalize(n * rise + (side1 * cos(turn) + side2 * sin(turn)) * across);
	const float4 light = RayLight(surface, direction, frac(random.x + random.y));

	// The projection onto the first two bands of spherical harmonics, with the cosine lobe folded in, over pi. With rays
	// weighted by the cosine, the light the probe's own surface receives is the rays' mean: half of it is the constant
	// part, half the change along the normal. The change across the normal, which lights surfaces leaning from it, is
	// each ray's light times its lean over its rise, held where the ray grazes, or the few rays there would swing it.
	const float share = 1.0 / float(ScreenProbeRays);
	const float3 along = n + (direction - n * rise) / max(rise, GrazeRise);
	SharedConstant[ray] = float4(light.rgb * (0.5 * share), light.a * share);
	SharedAlongX[ray] = light.rgb * (along.x * 0.5 * share);
	SharedAlongY[ray] = light.rgb * (along.y * 0.5 * share);
	SharedAlongZ[ray] = light.rgb * (along.z * 0.5 * share);
	GroupMemoryBarrierWithGroupSync();
	[unroll]
	for (uint width = ScreenProbeRays / 2; width > 0; width >>= 1)
	{
		if (ray < width)
		{
			SharedConstant[ray] += SharedConstant[ray + width];
			SharedAlongX[ray] += SharedAlongX[ray + width];
			SharedAlongY[ray] += SharedAlongY[ray + width];
			SharedAlongZ[ray] += SharedAlongZ[ray + width];
		}
		GroupMemoryBarrierWithGroupSync();
	}
	// The sky's share, like the light, weighs each ray by how squarely it lights the surface: the rays' mean.
	const float2 facing = RavenOctahedralEncode(n);
	WriteProbe(tile, sharing, ray, SharedConstant[0],
		float4(SharedAlongX[0], float(cell + (sharing ? ScreenProbeShared : 0u))), SharedAlongY[0], SharedAlongZ[0],
		facing);
}
