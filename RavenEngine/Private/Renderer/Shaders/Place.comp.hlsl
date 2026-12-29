#include "GpuScene.hlsli"

// Draws what moves between fixed steps where the frame finds it (docs/CrowdsDesign.md, section 18): each object that
// follows a moving entity gets that entity's world, blended between the latest step's start and end, times the joint it
// is held at, if any, times its offset.
// BlendPlaces in Scene/TransformInterpolator.cpp blends the same way on the CPU.
[[vk::binding(RAVEN_SCENE_OBJECT_BYTES, 0)]] RWByteAddressBuffer ObjectBytes;
[[vk::binding(RAVEN_SCENE_PLACEMENTS, 0)]] StructuredBuffer<RavenPlacement> Placements;
[[vk::binding(RAVEN_SCENE_MOTIONS, 0)]] StructuredBuffer<RavenMotion> Motions;
[[vk::binding(RAVEN_SCENE_HELD_JOINTS, 0)]] StructuredBuffer<RavenHeldJoint> HeldJoints;

struct PlaceConstants
{
	uint ObjectCount;
	// How far the frame is from the step's start to its end, 0 to 1.
	float Alpha;
	uint2 Padding;
};

[[vk::push_constant]] PlaceConstants Place;

// The rotation of a matrix's upper 3x3 once its scale is divided out, with that scale; a mirror flips the first axis.
float4 RotationOf(float4 rows[3], out float3 scale)
{
	float3 x = float3(rows[0].x, rows[1].x, rows[2].x);
	float3 y = float3(rows[0].y, rows[1].y, rows[2].y);
	float3 z = float3(rows[0].z, rows[1].z, rows[2].z);
	scale = float3(length(x), length(y), length(z));
	if (dot(cross(x, y), z) < 0.0f)
		scale.x = -scale.x;
	const float3 a = scale.x != 0.0f ? x / scale.x : 0.0f.xxx;
	const float3 b = scale.y != 0.0f ? y / scale.y : 0.0f.xxx;
	const float3 c = scale.z != 0.0f ? z / scale.z : 0.0f.xxx;
	const float trace = a.x + b.y + c.z;
	if (trace > 0.0f)
	{
		const float s = sqrt(trace + 1.0f) * 2.0f;
		return float4((b.z - c.y) / s, (c.x - a.z) / s, (a.y - b.x) / s, 0.25f * s);
	}
	if (a.x > b.y && a.x > c.z)
	{
		const float s = sqrt(1.0f + a.x - b.y - c.z) * 2.0f;
		return float4(0.25f * s, (b.x + a.y) / s, (c.x + a.z) / s, (b.z - c.y) / s);
	}
	if (b.y > c.z)
	{
		const float s = sqrt(1.0f + b.y - a.x - c.z) * 2.0f;
		return float4((b.x + a.y) / s, 0.25f * s, (c.y + b.z) / s, (c.x - a.z) / s);
	}
	const float s = sqrt(1.0f + c.z - a.x - b.y) * 2.0f;
	return float4((c.x + a.z) / s, (c.y + b.z) / s, 0.25f * s, (a.y - b.x) / s);
}

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint object = id.x;
	if (object >= Place.ObjectCount)
		return;
	const RavenPlacement placement = Placements[object];
	if (placement.Motion == RAVEN_NO_MOTION)
		return;
	const uint base = object * 128u;
	// A hidden object rasterizes nothing wherever it is.
	if ((ObjectBytes.Load(base + 120u) & RAVEN_OBJECT_HIDDEN) != 0)
		return;
	const RavenMotion motion = Motions[placement.Motion];
	float3 fromScale, toScale;
	const float4 a = RotationOf(motion.From, fromScale);
	float4 b = RotationOf(motion.To, toScale);
	// The short way round.
	if (dot(a, b) < 0.0f)
		b = -b;
	float4 q = lerp(a, b, Place.Alpha);
	const float size = length(q);
	q = size > 0.0f ? q / size : b;
	const float3 scale = lerp(fromScale, toScale, Place.Alpha);
	const float3x3 rotation = float3x3(
		1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y - q.z * q.w), 2 * (q.x * q.z + q.y * q.w),
		2 * (q.x * q.y + q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z - q.x * q.w),
		2 * (q.x * q.z - q.y * q.w), 2 * (q.y * q.z + q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y));
	float4 blended[3];
	[unroll]
	for (uint row = 0; row < 3; ++row)
	{
		blended[row] = float4(rotation[row] * scale, lerp(motion.From[row].w, motion.To[row].w, Place.Alpha));
	}
	// Held at a joint: the joint comes between, as the holder's pose has it this frame.
	if (placement.Joint != RAVEN_NO_MOTION)
	{
		const RavenHeldJoint joint = HeldJoints[placement.Joint];
		float4 held[3];
		[unroll]
		for (uint row = 0; row < 3; ++row)
		{
			const float4 left = blended[row];
			held[row] = float4(
				dot(left.xyz, joint.Columns[0].xyz), dot(left.xyz, joint.Columns[1].xyz), dot(left.xyz, joint.Columns[2].xyz),
				dot(left.xyz, joint.Columns[3].xyz) + left.w);
		}
		blended = held;
	}
	// The object's rows: blended times its offset, both affine.
	float4 rows[3];
	[unroll]
	for (uint r = 0; r < 3; ++r)
	{
		const float4 left = blended[r];
		rows[r] = float4(
			dot(left.xyz, float3(placement.Offset[0].x, placement.Offset[1].x, placement.Offset[2].x)),
			dot(left.xyz, float3(placement.Offset[0].y, placement.Offset[1].y, placement.Offset[2].y)),
			dot(left.xyz, float3(placement.Offset[0].z, placement.Offset[1].z, placement.Offset[2].z)),
			dot(left.xyz, float3(placement.Offset[0].w, placement.Offset[1].w, placement.Offset[2].w)) + left.w);
		ObjectBytes.Store4(base + r * 16u, asuint(rows[r]));
	}
	// A sprite keeps its texture rectangle where a mesh's normal matrix goes.
	if ((placement.Flags & RAVEN_PLACEMENT_SPRITE) != 0)
		return;
	// The normal matrix's columns, as TryNormalMatrix writes them: the inverse transpose of the upper 3x3.
	const float3 x = float3(rows[0].x, rows[1].x, rows[2].x);
	const float3 y = float3(rows[0].y, rows[1].y, rows[2].y);
	const float3 z = float3(rows[0].z, rows[1].z, rows[2].z);
	const float determinant = dot(x, cross(y, z));
	const float inverse = determinant != 0.0f ? 1.0f / determinant : 0.0f;
	float3 columns[3] = { cross(y, z) * inverse, cross(z, x) * inverse, cross(x, y) * inverse };
	if (determinant == 0.0f)
	{
		columns[0] = float3(1, 0, 0);
		columns[1] = float3(0, 1, 0);
		columns[2] = float3(0, 0, 1);
	}
	[unroll]
	for (uint column = 0; column < 3; ++column)
		ObjectBytes.Store4(base + 48u + column * 16u, asuint(float4(columns[column], 0.0f)));
}
