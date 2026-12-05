#include "Raven/Material.hlsli"

// The outline pass's program (docs/VisualQualityDesign.md, V8): each outlined mesh writes its outline's color and
// width into the outline image, the nearest one winning by depth. A Visible outline covers only what the camera sees
// of its mesh: a fragment farther than the scene's depth there discards. Cut-out materials discard where the scene
// does. It reads what Color.vert.hlsl writes for the outline view: the UV, the outline word and the material.
struct OutlineFragmentInput
{
	[[vk::location(1)]] float2 UV : TEXCOORD0;
	[[vk::location(6)]] nointerpolation uint Outline : TEXCOORD3;
	[[vk::location(7)]] nointerpolation uint Material : TEXCOORD4;
};

// The outline pass draws without the scene's sub-pixel jitter, so a Visible outline is tested against the farthest
// scene depth among the nearest pixels, which include whatever the scene saw at this unjittered position, and still
// covers its mesh where that depth lies this far in front, in metres plus a share of the distance (slopes).
static const float OutlineDepthSlack = 0.02;
static const float OutlineDepthShare = 0.01;

// Metres in front of the camera at a reverse-Z depth; far for the cleared far plane.
float OutlineViewDepth(float raw)
{
	const float4 outline = RavenFrameData.Outline;
	return asuint(RavenFrameData.LocalLights.y) != 0u ? outline.w / max(raw + outline.z, 1.0e-7) :
		(outline.w - raw) / outline.z;
}

float4 PSMain(OutlineFragmentInput outline, float4 position : SV_Position) : SV_Target0
{
	const RavenMaterialData material = RavenMaterials[outline.Material];
	if ((material.Flags & RAVEN_MATERIAL_CUTOUT) != 0u)
	{
		RavenFragmentInput input = (RavenFragmentInput)0;
		input.UV = outline.UV;
		input.Material = outline.Material;
		clip(RavenMaterialAlpha(input) - material.AlphaCutoff);
	}
	if ((outline.Outline & RAVEN_OUTLINE_ALWAYS) == 0u)
	{
		const uint depth = asuint(RavenFrameData.Outline.x);
		uint width;
		uint height;
		RavenTextures[depth].GetDimensions(width, height);
		// Reverse-Z: the farthest is the smallest depth.
		float farthest = 1.0;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
			{
				const int2 texel = clamp(int2(position.xy) + int2(x, y), int2(0, 0), int2(width - 1, height - 1));
				farthest = min(farthest, RavenTextures[depth].Load(int3(texel, 0)).r);
			}
		const float scene = OutlineViewDepth(farthest);
		if (OutlineViewDepth(position.z) > scene * (1.0 + OutlineDepthShare) + OutlineDepthSlack)
			discard;
	}
	// The color's sRGB bytes as written, and the width as a share of the widest, so zero alpha means no outline.
	const uint word = outline.Outline;
	const float3 color = float3(word & 0xffu, (word >> 8) & 0xffu, (word >> 16) & 0xffu) / 255.0;
	const float width = float(((word >> RAVEN_OUTLINE_WIDTH_SHIFT) & (RAVEN_OUTLINE_MAX_WIDTH - 1)) + 1u);
	return float4(color, width / RAVEN_OUTLINE_MAX_WIDTH);
}
