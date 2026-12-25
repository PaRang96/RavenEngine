#include "Raven/Material.hlsli"

// Debug view: which LOD each object draws (docs/CrowdsDesign.md, CR2). White is the full mesh, then green, blue, orange
// and red for LOD1 to LOD4; dark grey is a mesh that has no LODs. Shaded a little by the normal, so shapes still show.
static const float3 LodColors[RAVEN_MESH_LODS] = { float3(0.92, 0.92, 0.92), float3(0.25, 0.80, 0.35),
	float3(0.25, 0.50, 1.00), float3(1.00, 0.60, 0.10), float3(0.95, 0.15, 0.20) };

RavenSceneOutput PSMain(RavenFragmentInput input)
{
	// The vertex program writes the LOD where the shaded views read a texture (RAVEN_LOD_VIEW).
	const float3 color = input.Texture < RAVEN_MESH_LODS ? LodColors[input.Texture] : float3(0.30, 0.30, 0.30);
	const float shade = 0.65 + 0.35 * dot(normalize(input.Normal), normalize(float3(0.4, -0.5, 0.75)));
	return RavenOutput(input, float4(color * shade, 1.0));
}
