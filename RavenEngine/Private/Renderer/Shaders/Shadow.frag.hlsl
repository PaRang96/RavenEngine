#include "Raven/Material.hlsli"

// The shadow pass's cut-out program (docs/VisualQualityDesign.md, T8): a caster whose material has an
// alpha cutoff discards where its base color's alpha falls below it, so leaves cast leaf-shaped shadows.
// Opaque casters draw depth only, without a fragment program. It reads only what Shadow.vert.hlsl writes.
struct ShadowFragmentInput
{
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
};

void PSMain(ShadowFragmentInput shadow)
{
	RavenFragmentInput input = (RavenFragmentInput)0;
	input.UV = shadow.UV;
	input.Material = shadow.Material;
	const MaterialData material = RavenMaterials[input.Material];
	const float alpha = RavenMaterialTexture(input, 0, RavenMaterialUV(input)).a * material.BaseColor.a;
	clip(alpha - material.AlphaCutoff);
}
