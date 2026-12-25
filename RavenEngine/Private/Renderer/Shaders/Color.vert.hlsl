// The engine's lit vertex program (docs/GpuDrivenDesign.md, G5). A material shader that defines
// RAVEN_OFFSET_BOUND also gets a vertex program compiled from its own source followed by this file,
// which moves each vertex by the material's RavenOffset (docs/RenderingContentDesign.md, B0 contract 2).

#include "Raven/Material.hlsli"
#include "SkinnedVertex.hlsli"

// The view being drawn (docs/VisualQualityDesign.md, T3): 0 is the camera, 1 to 4 the sun's shadow cascades, and
// from RAVEN_FIRST_LOCAL_SHADOW_VIEW on a local light's shadow tile (V6b), which draw these same objects from the
// slots their own culling wrote. RAVEN_OUTLINE_VIEW is the camera without its jitter, for the outline pass (V8);
// RAVEN_LOD_VIEW the camera, telling the LOD view which LOD each object draws.
struct RavenViewConstants
{
	uint Index;
};
[[vk::push_constant]] RavenViewConstants RavenView;

// GPU-driven objects (docs/GpuDrivenDesign.md, G5): culling wrote this draw's visible slots.
[[vk::binding(RAVEN_SCENE_OBJECTS, 2)]] StructuredBuffer<RavenObjectData> Objects;
[[vk::binding(RAVEN_SCENE_VISIBLE, 2)]] StructuredBuffer<uint> Visible;
[[vk::binding(RAVEN_SCENE_COMMANDS, 2)]] StructuredBuffer<RavenDrawCommand> Commands;
[[vk::binding(RAVEN_SCENE_PREVIOUS_OBJECTS, 2)]] StructuredBuffer<RavenObjectData> PreviousObjects;
// Read for skinned objects only (docs/SkeletalAnimationDesign.md, T6).
[[vk::binding(RAVEN_SCENE_MESHES, 2)]] StructuredBuffer<RavenMeshData> Meshes;
[[vk::binding(RAVEN_SCENE_PREVIOUS_POSITIONS, 2)]] ByteAddressBuffer PreviousPositions;
[[vk::binding(RAVEN_SCENE_SKINNED_VERTICES, 2)]] ByteAddressBuffer SkinnedVertices;

#ifdef RAVEN_OFFSET_BOUND
// The declared bound, kept in the compiled program as specialization constant 1 so the engine reads
// it for culling; the offset is clamped to it, so a vertex never leaves the bounds culling assumes.
[[vk::constant_id(1)]] const float RavenOffsetBound = RAVEN_OFFSET_BOUND;
#endif

struct VertexInput
{
	[[vk::location(0)]] float3 Position : POSITION;
	[[vk::location(1)]] float3 Color : COLOR0;
	[[vk::location(2)]] float3 Normal : NORMAL;
	[[vk::location(3)]] float2 UV : TEXCOORD0;
	[[vk::location(4)]] float4 Tangent : TANGENT;
};

// Matches RavenFragmentInput in Raven/Material.hlsli; the clip position is VSMain's own output.
struct VertexOutput
{
	[[vk::location(0)]] float3 Color : COLOR0;
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(2)]] float3 Normal : NORMAL;
	[[vk::location(3)]] float4 Tangent : TANGENT;
	[[vk::location(6)]] nointerpolation uint Texture : TEXCOORD3;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
	[[vk::location(8)]] float3 WorldPosition : TEXCOORD5;
	[[vk::location(9)]] float4 PreviousClip : TEXCOORD6;
};

// Where a skinned vertex was in the previous frame, in its object's space: it moved by itself too.
float3 PreviousPosition(RavenObjectData object, RavenObjectData previous, float3 position, uint vertex)
{
	const RavenMeshData mesh = Meshes[object.Group];
	const uint own = vertex - uint(mesh.VertexOffset);
	if ((mesh.Skin & RAVEN_SHARED_SKIN) == 0)
		return asfloat(PreviousPositions.Load3((mesh.SkinDetail + own) * 12u));
	// A crowd unit showed another shared skin of the same mesh, which is still kept. Where that one lacks this vertex, or
	// the unit had a skin of its own, only the unit's movement counts.
	const RavenMeshData before = Meshes[previous.Group];
	if (previous.Group == object.Group || (before.Skin & RAVEN_SHARED_SKIN) == 0 || before.VertexOffset != mesh.VertexOffset ||
		own >= before.SkinDetail)
		return position;
	return RavenSkinnedPosition(SkinnedVertices, (before.Skin & ~RAVEN_SHARED_SKIN) - 1u + own);
}

// The LOD this instance draws, for the LOD view: the instances of a group's LODs follow each other, a region for each.
uint LodOf(RavenObjectData object, uint instance)
{
	const RavenMeshData mesh = Meshes[object.Group];
	if (mesh.LodCount <= 1u)
		return RAVEN_NO_LODS;
	uint lod = mesh.LodCount - 1u;
	while (lod > 0u && instance < Commands[mesh.CommandIndex + lod].FirstInstance)
		--lod;
	return lod;
}

// SV_VertexID is the Vulkan vertex index, which includes the command's vertexOffset.
// SV_InstanceID is the Vulkan instance index, which includes the command's firstInstance.
// The clip position is Invariant (SPIR-V decoration 18; a separate output, since the decoration may not sit on a
// struct member): every pipeline running this program computes the same position, which the depth prepass and the
// shaded pass's EQUAL test rely on.
// A local light's tile clips at its near plane, as Shadow.vert.hlsl explains; every other view keeps everything.
VertexOutput VSMain(VertexInput input, uint vertex : SV_VertexID, uint instance : SV_InstanceID,
	[[vk::ext_decorate(18)]] out float4 clipPosition : SV_Position, out float clipDistance : SV_ClipDistance0)
{
	const uint slot = Visible[instance];
	const RavenObjectData object = Objects[slot];
	const RavenMaterialData material = RavenMaterials[object.Material];
	// Where the vertex was last frame, for motion vectors (docs/VisualQualityDesign.md, V-C).
	const RavenObjectData previous = PreviousObjects[slot];
	float3 previousPosition = input.Position;
	uint skinned;
	if (RavenFindSkinnedVertex(object, Meshes, vertex, skinned))
	{
		const RavenSkinnedVertex moved = RavenLoadSkinnedVertex(SkinnedVertices, skinned);
		input.Position = moved.Position;
		input.Normal = moved.Normal;
		input.Tangent = moved.Tangent;
		previousPosition = PreviousPosition(object, previous, moved.Position, vertex);
	}
	VertexOutput output;
	const float4 local = float4(input.Position, 1.0);
	float3 world = float3(dot(object.World[0], local), dot(object.World[1], local), dot(object.World[2], local));
	const float4 previousLocal = float4(previousPosition, 1.0);
	float3 previousWorld = float3(dot(previous.World[0], previousLocal), dot(previous.World[1], previousLocal),
		dot(previous.World[2], previousLocal));
	output.Normal = object.Normal[0].xyz * input.Normal.x + object.Normal[1].xyz * input.Normal.y
		+ object.Normal[2].xyz * input.Normal.z;
	// Tangents follow the surface, so they take the object's own linear part; the fragment stage
	// re-orthogonalizes against the normal. A mirroring transform flips the bitangent.
	const float3 tangent = float3(dot(object.World[0].xyz, input.Tangent.xyz), dot(object.World[1].xyz, input.Tangent.xyz),
		dot(object.World[2].xyz, input.Tangent.xyz));
	const float handedness = dot(cross(object.World[0].xyz, object.World[1].xyz), object.World[2].xyz) < 0.0 ? -1.0 : 1.0;
	output.Tangent = float4(tangent, input.Tangent.w * handedness);
	output.Color = input.Color * object.Tint.rgb * material.BaseColor.rgb;
#ifdef RAVEN_OFFSET_BOUND
	RavenOffsetInput hook;
	hook.Position = input.Position;
	hook.Normal = input.Normal;
	hook.WorldPosition = world;
	hook.WorldNormal = output.Normal;
	hook.UV = input.UV;
	hook.Color = output.Color;
	hook.Material = object.Material;
	float3 offset = RavenOffset(hook);
	const float length2 = dot(offset, offset);
	if (length2 > RavenOffsetBound * RavenOffsetBound)
		offset *= RavenOffsetBound * rsqrt(length2);
	world += offset;
	// The offset's own motion is not tracked: last frame's position takes this frame's offset.
	previousWorld += offset;
#ifdef RAVEN_OFFSET_NORMAL
	// Normals are not re-derived from the offset; a shader that needs them returns its own.
	output.Normal = RavenOffsetNormal(hook, output.Normal);
#endif
#endif
	// Precise: the camera's depth prepass runs this program in another pipeline, and the shaded pass must meet
	// exactly the depth it wrote (docs/VisualQualityDesign.md, V6 light cost).
	precise float4 position;
	clipDistance = 1.0;
	if (RavenView.Index == 0 || RavenView.Index >= RAVEN_LOD_VIEW)
	{
		position = RavenFrameData.ViewProjection[0] * world.x + RavenFrameData.ViewProjection[1] * world.y
			+ RavenFrameData.ViewProjection[2] * world.z + RavenFrameData.ViewProjection[3];
		// Outlines are drawn after the anti-aliasing resolve, so they keep still instead of following the jitter.
		if (RavenView.Index == RAVEN_OUTLINE_VIEW)
			position.xy -= RavenFrameData.Jitter.xy * position.w;
	}
	else if (RavenView.Index < RAVEN_FIRST_LOCAL_SHADOW_VIEW)
	{
		const uint cascade = (RavenView.Index - 1) * 4;
		position = RavenFrameData.ShadowViewProjection[cascade] * world.x +
			RavenFrameData.ShadowViewProjection[cascade + 1] * world.y +
			RavenFrameData.ShadowViewProjection[cascade + 2] * world.z + RavenFrameData.ShadowViewProjection[cascade + 3];
	}
	else
	{
		const RavenShadowMatrix matrix = RavenShadowMatrices[RavenView.Index - RAVEN_FIRST_LOCAL_SHADOW_VIEW];
		position = matrix.Columns[0] * world.x + matrix.Columns[1] * world.y + matrix.Columns[2] * world.z +
			matrix.Columns[3];
		clipDistance = position.w - position.z;
	}
	clipPosition = position;
	output.PreviousClip = RavenFrameData.PreviousViewProjection[0] * previousWorld.x +
		RavenFrameData.PreviousViewProjection[1] * previousWorld.y + RavenFrameData.PreviousViewProjection[2] * previousWorld.z +
		RavenFrameData.PreviousViewProjection[3];
	output.UV = input.UV;
	// The outline pass reads the object's outline word, and the LOD view its LOD, where the other passes read the base
	// color's texture.
	output.Texture = material.Textures.x;
	if (RavenView.Index == RAVEN_OUTLINE_VIEW)
		output.Texture = object.Outline;
	else if (RavenView.Index == RAVEN_LOD_VIEW)
		output.Texture = LodOf(object, instance);
	output.Material = object.Material;
	output.WorldPosition = world;
	return output;
}
