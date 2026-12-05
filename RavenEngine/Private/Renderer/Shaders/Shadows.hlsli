// The sun's cascaded shadow and the shadow filter it shares with local lights (docs/VisualQualityDesign.md, T8,
// V6b). Engine-internal: Raven/Material.hlsli includes it where these functions are needed, after the frame, scene
// and texture bindings it reads; it is not part of the material contract and may change with any step.
#ifndef RAVEN_SHADOWS_HLSLI
#define RAVEN_SHADOWS_HLSLI

// A 3 x 3 bilinear percentage-closer filter of a reverse-Z depth image (docs/VisualQualityDesign.md, T8): the share
// of the texels around texelPosition (in texels, less half a texel) whose stored depth is not nearer the light than
// depth. It averages three bilinear lookups a texel apart along each axis, centred on the position: four gathers
// cover the 4 x 4 texels from base - 1 to base + 2, weighted (1 - f, 1, 1, f), so the result moves smoothly as the
// position crosses texels and reads at most RAVEN_SHADOW_FILTER_REACH texels away. texel is one over the image's
// size.
float RavenShadowFilter(uint element, float2 texelPosition, float2 texel, float depth)
{
	const float2 base = floor(texelPosition);
	const float2 f = texelPosition - base;
	// Gather order: (0, 1), (1, 1), (1, 0), (0, 0) of the 2 x 2 texels around the coordinate.
	const float4 g00 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(0.0, 0.0)) * texel), depth);
	const float4 g10 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(2.0, 0.0)) * texel), depth);
	const float4 g01 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(0.0, 2.0)) * texel), depth);
	const float4 g11 = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + float2(2.0, 2.0)) * texel), depth);
	// Rows of the 4 x 4 block, weighted (1 - f, 1, 1, f) along each axis.
	const float4 row0 = float4(g00.w, g00.z, g10.w, g10.z);
	const float4 row1 = float4(g00.x, g00.y, g10.x, g10.y);
	const float4 row2 = float4(g01.w, g01.z, g11.w, g11.z);
	const float4 row3 = float4(g01.x, g01.y, g11.x, g11.y);
	const float4 weights = float4(1.0 - f.x, 1.0, 1.0, f.x);
	const float4 rows = float4(dot(row0, weights), dot(row1, weights), dot(row2, weights), dot(row3, weights));
	return dot(rows, float4(1.0 - f.y, 1.0, 1.0, f.y)) / 9.0;
}

// One bilinear percentage-closer lookup (V10): the share of the 2 x 2 texels around texelPosition (in texels, less half
// a texel) whose stored depth is not nearer the light than depth, weighted by where the position sits between them.
// Harder edges than RavenShadowFilter at a quarter of its reads; it reads at most RAVEN_SHADOW_HARD_FILTER_REACH
// texels away.
float RavenShadowFilterHard(uint element, float2 texelPosition, float2 texel, float depth)
{
	const float2 base = floor(texelPosition);
	const float2 f = texelPosition - base;
	// Gather order: (0, 1), (1, 1), (1, 0), (0, 0).
	const float4 g = step(RavenTextures[NonUniformResourceIndex(element)].GatherRed(RavenSamplers[0],
		(base + 1.0) * texel), depth);
	return lerp(lerp(g.w, g.z, f.x), lerp(g.x, g.y, f.x), f.y);
}

// Shadow texels a receiver moves along its geometric normal: more at grazing light (0 facing the light, 1 edge-on).
float RavenShadowNormalOffset(float grazing)
{
	return RAVEN_SHADOW_NORMAL_OFFSET + RAVEN_SHADOW_GRAZING_OFFSET * grazing;
}

// How much of the sun reaches a world position through one shadow cascade, 0 to 1, or -1 when the
// position lies outside the cascade's square (docs/VisualQualityDesign.md, T8).
float RavenShadowCascade(uint cascade, float3 position)
{
	const uint column = cascade * 4;
	const float4 clip = RavenFrameData.ShadowViewProjection[column] * position.x +
		RavenFrameData.ShadowViewProjection[column + 1] * position.y +
		RavenFrameData.ShadowViewProjection[column + 2] * position.z + RavenFrameData.ShadowViewProjection[column + 3];
	const float2 local = clip.xy * 0.5 + 0.5;
	const float texel = RavenFrameData.Shadow.z;
	const float share = RavenFrameData.Shadow.w;
	// The filter's reach keeps it inside the cascade's own square of the atlas.
	const float margin = RAVEN_SHADOW_FILTER_REACH * texel / share;
	if (any(local < margin) || any(local > 1.0 - margin))
		return -1.0;
	const float2 atlas = (local + float2(cascade & 1u, cascade >> 1u)) * share;
	// Reverse-Z: a larger stored depth is nearer the sun. Receivers nearer than the cascade's near plane
	// compare as nearest.
	const float depth = min(clip.z, 1.0);
	return RavenShadowFilter(asuint(RavenFrameData.Shadow.x), atlas / texel - 0.5, texel, depth);
}

// Metres along the camera's forward axis to a world position.
float RavenViewDepth(float3 position)
{
	const float4 row = float4(RavenFrameData.View[0].z, RavenFrameData.View[1].z, RavenFrameData.View[2].z,
		RavenFrameData.View[3].z);
	return -dot(row, float4(position, 1.0));
}

// The cascade that shades a view depth, or the cascade count beyond the last.
uint RavenShadowCascadeAt(float viewDepth)
{
	const uint count = asuint(RavenFrameData.Shadow.y);
	uint cascade = 0;
	while (cascade < count && viewDepth >= RavenFrameData.ShadowEnds[cascade])
		++cascade;
	return cascade;
}

// How much of the sun reaches a surface, 0 to 1 (docs/VisualQualityDesign.md, T8). The position moves
// along the geometric normal by a texel or two, more at grazing light, so a surface does not shadow
// itself; near its end each cascade fades into the next, and the last into full light.
float RavenSunShadow(float3 position, float3 geometricNormal)
{
	const uint count = asuint(RavenFrameData.Shadow.y);
	if (count == 0)
		return 1.0;
	const float viewDepth = RavenViewDepth(position);
	const uint cascade = RavenShadowCascadeAt(viewDepth);
	if (cascade >= count)
		return 1.0;
	const float grazing = 1.0 - saturate(dot(geometricNormal, -RavenFrameData.SunDirection.xyz));
	const float offset = RavenShadowNormalOffset(grazing);
	const float lit = RavenShadowCascade(cascade, position + geometricNormal * RavenFrameData.ShadowTexels[cascade] * offset);
	const bool outside = lit < 0.0;
	const float blendStart = RavenFrameData.ShadowBlendStarts[cascade];
	if (!outside && viewDepth <= blendStart)
		return lit;
	// The next cascade takes over at the fade, or at once where this one's square ends.
	float next = 1.0;
	if (cascade + 1 < count)
	{
		next = RavenShadowCascade(cascade + 1,
			position + geometricNormal * RavenFrameData.ShadowTexels[cascade + 1] * offset);
		next = next < 0.0 ? 1.0 : next;
	}
	if (outside)
		return next;
	const float t = saturate((viewDepth - blendStart) / max(RavenFrameData.ShadowEnds[cascade] - blendStart, 1.0e-4));
	return lerp(lit, next, t);
}

// The cascade debug view's tint (Debug.x 1): red, green, blue and yellow, white beyond the last cascade, however
// many the quality tier draws.
float3 RavenShadowCascadeTint(float3 position)
{
	const uint cascade = RavenShadowCascadeAt(RavenViewDepth(position));
	const float3 tints[4] = { float3(1.0, 0.35, 0.35), float3(0.35, 1.0, 0.35), float3(0.4, 0.55, 1.0),
		float3(1.0, 0.9, 0.3) };
	return cascade >= asuint(RavenFrameData.Shadow.y) ? float3(1.0, 1.0, 1.0) : tints[min(cascade, 3u)];
}

#endif
