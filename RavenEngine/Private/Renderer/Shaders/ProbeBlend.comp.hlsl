// The probe update's second pass (docs/GlobalIlluminationDesign.md, T2, T3, G2): one group per updated probe. Each texel
// of its light map averages the rays' light by the cosine to the texel's direction; each texel of its distance map
// averages the rays' distances, and their squares, by a sharper lobe. Both blend into what the probe held: the mean of
// its updates since a change reset it, then RAVEN_PROBE_HYSTERESIS (RavenProbeKeep, G6); or replace it where the slot
// held another cell's probe or none, held it switched off, or traced it from elsewhere. Then each map is written with
// its border, the octahedral map's neighbours across its edges, so filtered reads stay inside the tile.
//
// The same rays classify and move the probe (GI-G steps 1 and 2, Relocate). One with more than a quarter of its rays
// starting on or inside geometry is written switched off at once: that is a fact about the scene, not a noisy estimate
// to average. One nearer a surface than its clearance is moved away from it for its next update, and one far from every
// surface moves back toward its grid point. Its placement records where these maps were traced from; RavenProbeMoves,
// where the next update traces.
#include "Raven/Bindless.hlsli"
#include "Raven/Frame.hlsli"

[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

#include "Raven/Probes.hlsli"
#include "ProbeUpdate.hlsli"

[[vk::binding(RAVEN_PROBE_IRRADIANCE_BINDING, RAVEN_PROBE_SET)]] [[vk::image_format("rgba16f")]]
RWTexture2D<float4> IrradianceAtlas;
// Two halves per texel, the mean distance and its square; shading reads the same image as R16G16_SFLOAT.
[[vk::binding(RAVEN_PROBE_DISTANCE_BINDING, RAVEN_PROBE_SET)]] [[vk::image_format("r32ui")]] RWTexture2D<uint> DistanceAtlas;
// One texel per probe tile (RavenProbePlacement).
[[vk::binding(RAVEN_PROBE_PLACEMENT_BINDING, RAVEN_PROBE_SET)]] [[vk::image_format("rgba16f")]]
RWTexture2D<float4> Placements;

// How sharply a distance texel favours the rays nearest its direction: a cosine to this power. DDGI uses 50 with 256
// rays; with 64 a wider lobe still reaches a ray from every texel.
static const float DistanceSharpness = 20.0;
// The most light a probe stores: half precision holds up to 65504.
static const float LightLimit = 6.0e4;

// A probe is switched off when more than this share of its rays start on a surface (nearer than TouchingDistance of its
// clearance) or inside one, as DDGI switches off one that sees too many back faces; once off, it comes back below
// ReturnShare, so a probe near the line does not flicker as the rays turn. A probe on a flat floor has half its rays on
// it.
static const float TouchingShare = 0.25;
static const float ReturnShare = 0.125;
static const float TouchingDistance = 0.1;
// A moved probe goes back toward its grid point only once every surface is farther than MoveBackFrom clearances, and
// keeps MoveBackKeep: between the two it stays, so the turning rays' small errors do not move it back and forth.
static const float MoveBackFrom = 1.5;
static const float MoveBackKeep = 1.25;
// The rays within this cosine of the way out tell how much room lies there.
static const float RoomCosine = 0.5;
// A probe traced this far, in spacings, from where its maps were traced starts its maps afresh.
static const float RestartMove = 0.05;
// Farther than any distance a ray brings back.
static const float Unreached = 1.0e30;

groupshared float4 RayLight[RAVEN_PROBE_RAYS];
groupshared float3 RayDirection[RAVEN_PROBE_RAYS];
groupshared float4 Irradiance[RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE];
groupshared float2 Distance[RAVEN_PROBE_DISTANCE * RAVEN_PROBE_DISTANCE];
// Relocate's answer for the whole group.
groupshared uint ProbeOff;
groupshared float3 NextOffset;

// The interior texel a tile texel copies: itself inside, and across the octahedral map's edge on the border.
int2 BorderSource(int2 texel, int size)
{
	int2 inner = texel - 1;
	if (inner.x < 0 || inner.x >= size)
		inner.y = size - 1 - inner.y;
	if (inner.y < 0 || inner.y >= size)
		inner.x = size - 1 - inner.x;
	return clamp(inner, 0, size - 1);
}

float3 TexelDirection(uint index, uint size)
{
	const float2 texel = float2(index % size, index / size) + 0.5;
	return RavenOctahedralDecode(texel / size * 2.0 - 1.0);
}

// What the rays say about the probe (GI-G steps 1 and 2).
struct Relocation
{
	bool Off;
	// Where the next update traces from, in spacings from the grid point.
	float3 Next;
};

// From the rays traced at traced (spacings from the grid point), the probe's clearance there (RavenProbeClearance) and
// whether it was off. Off when too many rays start on or inside a surface. Inside geometry, where every ray starts, it
// goes back to its grid point: which side of a surface is open the voxel copy cannot tell, so a way out would as often
// lead under a floor (the grid point is then where it stays off, or where the scene that moved onto it has gone).
// Elsewhere it moves away from the surfaces nearer than its clearance, by no more than the room on the far side leaves,
// and back toward its grid point when nothing is near. Never past RavenProbeMoveLimit. A ray that meets a surface where
// it starts touches it whatever the clearance: a probe on the far face of the copy's coarsest level reads none
// (RavenVoxelSizeAt leaves that face out), yet its rays walk into the level from there and meet the ground at once, as
// the 4 m and 16 m probes under the Battle's back rows did.
Relocation Relocate(float3 traced, float spacing, float clearance, bool wasOff)
{
	Relocation result;
	bool inside = false;
	uint touching = 0;
	float nearest = Unreached;
	float3 push = float3(0.0, 0.0, 0.0);
	for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
	{
		const float reach = RayLight[ray].w;
		if (reach < 0.0)
		{
			inside = true;
			++touching;
			continue;
		}
		nearest = min(nearest, reach);
		if (reach < clearance)
			push += (clearance - reach) * RayDirection[ray];
		if (reach <= 0.0 || reach < TouchingDistance * clearance)
			++touching;
	}
	const float share = float(touching) / float(RAVEN_PROBE_RAYS);
	result.Off = share > (wasOff ? ReturnShare : TouchingShare);
	float3 next = traced * spacing;
	if (inside)
		next = float3(0.0, 0.0, 0.0);
	else if (nearest < clearance && dot(push, push) > 1.0e-12)
	{
		const float3 away = -normalize(push);
		float room = Unreached;
		for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
			if (RayLight[ray].w >= 0.0 && dot(RayDirection[ray], away) > RoomCosine)
				room = min(room, RayLight[ray].w);
		next += away * min(clearance - nearest, max(room - clearance, 0.0));
	}
	else if (nearest > MoveBackFrom * clearance && dot(next, next) > 0.0)
	{
		const float moved = length(next);
		next -= next / moved * min(moved, nearest - MoveBackKeep * clearance);
	}
	const float moved = length(next) / spacing;
	if (moved > RavenProbeMoveLimit)
		next *= RavenProbeMoveLimit / moved;
	result.Next = next / spacing;
	return result;
}

[numthreads(RAVEN_PROBE_BLEND_GROUP, 1, 1)]
void CSMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
	uint cascade;
	int3 slot;
	RavenUpdatedProbe(group.x, cascade, slot);
	const int3 cell = RavenProbeCell(cascade, slot);
	const float tag = RavenProbeTag(cell);
	const uint2 tile = RavenProbeTile(cascade, slot);
	const uint2 irradianceCorner = tile * RavenIrradianceTile;
	const uint2 distanceCorner = tile * RavenDistanceTile;
	const uint index = RavenProbeIndex(cascade, slot);
	const RavenProbeState state = RavenDecodeProbeState(RavenProbeStates[index]);
	const float spacing = RavenFrameData.ProbeCascades[cascade].w;
	const float3 traced = RavenProbeTracedOffset(state, index);
	// Distances past two spacings count as two: the visibility test only needs to reach the neighbouring probes.
	const float limit = 2.0 * spacing;
	// The slot keeps its light only where it held this cell's probe, switched on and traced from about here, and keeps
	// less of it after a reset. A probe switched off or moved until now starts again (G8, GI-G step 2).
	const bool holdsCell = RavenProbeHolds(IrradianceAtlas[irradianceCorner + 1].a, cell) && !state.New;
	const RavenProbePlacement before = RavenDecodeProbePlacement(Placements[tile]);
	const bool held = holdsCell && !before.Off && length(traced - before.Offset) <= RestartMove;
	const float keep = held ? RavenProbeKeep(state) : 0.0;

	if (thread < RAVEN_PROBE_RAYS)
	{
		RayLight[thread] = RavenProbeRays[group.x * RAVEN_PROBE_RAYS + thread];
		RayDirection[thread] = RavenProbeRayDirection(thread, RavenProbeUpdate.Rotation);
	}
	GroupMemoryBarrierWithGroupSync();
	if (thread == 0)
	{
		const float3 position = (float3(cell) + traced) * spacing;
		const Relocation relocation = Relocate(traced, spacing, RavenProbeClearance(position, spacing),
			holdsCell && before.Off);
		ProbeOff = relocation.Off ? 1u : 0u;
		NextOffset = relocation.Next;
	}
	GroupMemoryBarrierWithGroupSync();
	const bool off = ProbeOff != 0u;

	// A probe switched off holds nothing; readers skip it by its placement.
	if (off)
	{
		Distance[thread] = float2(0.0, 0.0);
		if (thread < RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE)
			Irradiance[thread] = float4(0.0, 0.0, 0.0, tag);
	}
	else
	{
		const float3 direction = TexelDirection(thread, RAVEN_PROBE_DISTANCE);
		float2 sum = 0.0;
		float weights = 0.0;
		for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
		{
			// A ray that started inside geometry brings back no distance.
			if (RayLight[ray].w < 0.0)
				continue;
			const float weight = pow(saturate(dot(direction, RayDirection[ray])), DistanceSharpness);
			const float distance = min(RayLight[ray].w, limit);
			sum += weight * float2(distance, distance * distance);
			weights += weight;
		}
		const uint2 inner = uint2(thread % RAVEN_PROBE_DISTANCE, thread / RAVEN_PROBE_DISTANCE);
		const uint previous = DistanceAtlas[distanceCorner + 1 + inner];
		const float2 earlier = float2(f16tof32(previous), f16tof32(previous >> 16));
		const float2 measured = weights > 1.0e-4 ? sum / weights : earlier;
		Distance[thread] = held ? lerp(measured, earlier, keep) :
			(weights > 1.0e-4 ? measured : float2(limit, limit * limit));
	}
	if (!off && thread < RAVEN_PROBE_IRRADIANCE * RAVEN_PROBE_IRRADIANCE)
	{
		const float3 direction = TexelDirection(thread, RAVEN_PROBE_IRRADIANCE);
		// The light, and the share of rays that left the copy and saw the sky (G3).
		float4 sum = 0.0;
		float weights = 0.0;
		for (uint ray = 0; ray < RAVEN_PROBE_RAYS; ++ray)
		{
			if (RayLight[ray].w < 0.0)
				continue;
			const float weight = saturate(dot(direction, RayDirection[ray]));
			sum += weight * float4(RayLight[ray].rgb, RayLight[ray].w >= RAVEN_VOXEL_TRACE_LIMIT ? 1.0 : 0.0);
			weights += weight;
		}
		const uint2 inner = uint2(thread % RAVEN_PROBE_IRRADIANCE, thread / RAVEN_PROBE_IRRADIANCE);
		const float4 stored = IrradianceAtlas[irradianceCorner + 1 + inner];
		const float4 earlier = float4(stored.rgb, RavenProbeSky(stored.a, cell));
		const float4 measured = weights > 1.0e-4 ? sum / weights : earlier;
		const float4 blended = lerp(measured, earlier, keep);
		// Below half precision's largest value, so no probe turns infinite and spreads through the bounces.
		Irradiance[thread] = float4(min(blended.rgb, LightLimit), tag + RavenProbeSkyScale * blended.a);
	}
	GroupMemoryBarrierWithGroupSync();

	for (uint texelIndex = thread; texelIndex < RavenDistanceTile * RavenDistanceTile; texelIndex += RAVEN_PROBE_BLEND_GROUP)
	{
		const int2 texel = int2(texelIndex % RavenDistanceTile, texelIndex / RavenDistanceTile);
		const int2 source = BorderSource(texel, RAVEN_PROBE_DISTANCE);
		const float2 moments = Distance[source.y * RAVEN_PROBE_DISTANCE + source.x];
		DistanceAtlas[distanceCorner + uint2(texel)] = f32tof16(moments.x) | (f32tof16(moments.y) << 16);
	}
	if (thread < RavenIrradianceTile * RavenIrradianceTile)
	{
		const int2 texel = int2(thread % RavenIrradianceTile, thread / RavenIrradianceTile);
		const int2 source = BorderSource(texel, RAVEN_PROBE_IRRADIANCE);
		IrradianceAtlas[irradianceCorner + uint2(texel)] = Irradiance[source.y * RAVEN_PROBE_IRRADIANCE + source.x];
	}
	// Where these maps were traced from, and where the next update traces.
	if (thread == 0)
	{
		Placements[tile] = float4(traced, off ? RavenProbeOffMark : 0.0);
		RavenProbeMoves[index] = float4(NextOffset, 0.0);
	}
}
