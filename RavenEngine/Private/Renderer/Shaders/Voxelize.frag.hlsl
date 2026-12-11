// The voxel copy's fragment program (docs/GlobalIlluminationDesign.md, G1): the surface's colour and emitted light into
// the voxel the pixel falls in, averaged with the other surfaces there (Raven/Voxels.hlsli). Cut-out materials discard
// as the shaded view does.
#include "Raven/Material.hlsli"
#include "Raven/Voxels.hlsli"

void PSMain(RavenVoxelizeVarying voxel)
{
	RavenFragmentInput input = (RavenFragmentInput)0;
	input.Color = voxel.Color;
	input.UV = voxel.UV;
	input.Texture = voxel.Texture;
	input.Material = voxel.Material;
	const RavenMaterialData material = RavenMaterials[input.Material];
	const float2 uv = RavenMaterialUV(input);
	const float4 base = RavenMaterialTexture(input, 0, uv);
	RavenClipAlpha(input, base.a * material.BaseColor.a);
	const int3 cell = int3(floor(voxel.Voxel));
	if (any(cell < 0) || any(cell >= RAVEN_VOXEL_RESOLUTION))
		return;
	const float3 emissive = material.Textures.w != 0 ? RavenMaterialTexture(input, 3, uv).rgb : float3(1.0, 1.0, 1.0);
	RavenStoreVoxel(voxel.Level, cell, base.rgb * input.Color, material.Emissive.rgb * material.Emissive.w * emissive);
}
