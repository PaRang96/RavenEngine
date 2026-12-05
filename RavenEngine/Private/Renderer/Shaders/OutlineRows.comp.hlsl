// The outline's first spreading step (docs/VisualQualityDesign.md, V8): for each pixel, the nearest outlined pixel in
// its row within the widest outline, so the output pass needs only to look up and down its column to find the
// nearest one in the plane (the two passes of an exact Euclidean distance transform). An outlined pixel finds itself.
// The output keeps that pixel's color, and packs into A its distance and its outline's width less one as
// (distance * RAVEN_OUTLINE_MAX_WIDTH + width - 1) / 255; 1 means none in reach.
#include "Raven/Limits.hlsli"

[[vk::binding(0, 0)]] Texture2D<float4> RavenTextures[];
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> Output;

struct OutlineRowsConstants
{
	// The outline image's bindless element: color, and the width as a share of the widest (0 for none).
	uint Input;
	uint Width;
	uint Height;
	uint Padding;
};
[[vk::push_constant]] OutlineRowsConstants Rows;

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= Rows.Width || id.y >= Rows.Height)
		return;
	int nearest = RAVEN_OUTLINE_MAX_WIDTH + 1;
	float4 found = 0.0;
	for (int offset = -RAVEN_OUTLINE_MAX_WIDTH; offset <= RAVEN_OUTLINE_MAX_WIDTH; ++offset)
	{
		const int x = int(id.x) + offset;
		if (x < 0 || x >= int(Rows.Width) || abs(offset) >= nearest)
			continue;
		const float4 texel = RavenTextures[Rows.Input].Load(int3(x, int(id.y), 0));
		if (texel.a > 0.0)
		{
			nearest = abs(offset);
			found = texel;
		}
	}
	if (nearest > RAVEN_OUTLINE_MAX_WIDTH)
	{
		Output[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
		return;
	}
	const uint widthLess = uint(clamp(round(found.a * RAVEN_OUTLINE_MAX_WIDTH), 1.0, float(RAVEN_OUTLINE_MAX_WIDTH))) - 1u;
	Output[id.xy] = float4(found.rgb, float(uint(nearest) * RAVEN_OUTLINE_MAX_WIDTH + widthLess) / 255.0);
}
