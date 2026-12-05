// Decals (docs/VisualQualityDesign.md, V8, T17): pictures projected through boxes onto the lit surfaces inside them,
// read from this pixel's cluster after its lights, lowest sort order first, and blended into the surface before it is
// lit, so decals take the scene's light, shadows and fog like the surface under them. Forward shading needs no
// G-buffer for this (as in Doom 2016's clustered decals). Engine-internal: Raven/Material.hlsli includes it after
// LocalLights.hlsli, whose cluster lookup it shares; it is not part of the material contract and may change with any
// step.
#ifndef RAVEN_DECALS_HLSLI
#define RAVEN_DECALS_HLSLI

// A decal is full strength on surfaces facing its box's Z axis within about 60 degrees, and gone past about 78, so it
// does not smear down walls and the sides of what stands in it.
static const float RavenDecalFacingNone = 0.2;
static const float RavenDecalFacingFull = 0.5;
// It fades over the outer fifth of the box's half-height at its top and bottom.
static const float RavenDecalEndFade = 10.0;

// The surface with this pixel's decals over it: their tinted pictures replace the base color by their coverage, as a
// dielectric layer (metals under a decal lose their metal look where it covers), and add their light.
void RavenApplyDecals(RavenFragmentInput input, inout RavenSurface surface)
{
	const uint count = asuint(RavenFrameData.LocalLights.z);
	if (count == 0u)
		return;
	// The pictures are sampled inside a loop whose length varies per pixel: their footprints come from the world
	// position's derivatives, taken here, where every pixel of the quad runs.
	const float3 p = input.WorldPosition;
	const float3 dx = ddx(p);
	const float3 dy = ddy(p);
	const float3 geometric = normalize(input.Normal);
	const uint4 range = RavenClusterRanges[RavenCluster(input)];
	for (uint i = 0; i < range.w; ++i)
	{
		const RavenDecalData decal = RavenDecals[RavenClusterIndices[range.z + i]];
		const float4 position = float4(p, 1.0);
		const float3 local = float3(dot(decal.WorldToDecal[0], position), dot(decal.WorldToDecal[1], position),
			dot(decal.WorldToDecal[2], position));
		if (any(abs(local) > 0.5))
			continue;
		// The box's third row is the normal of its XY plane.
		const float facing = smoothstep(RavenDecalFacingNone, RavenDecalFacingFull,
			dot(geometric, normalize(decal.WorldToDecal[2].xyz)));
		float weight = decal.Color.a * facing * saturate((0.5 - abs(local.z)) * RavenDecalEndFade);
		if (weight <= 0.0)
			continue;
		// U along the box's +X, V down from its +Y edge.
		const float2 uv = float2(local.x + 0.5, 0.5 - local.y);
		float4 picture = 1.0;
		const uint element = asuint(decal.Picture.x);
		if (element != 0u)
		{
			const float2 uvX = float2(dot(decal.WorldToDecal[0].xyz, dx), -dot(decal.WorldToDecal[1].xyz, dx));
			const float2 uvY = float2(dot(decal.WorldToDecal[0].xyz, dy), -dot(decal.WorldToDecal[1].xyz, dy));
			picture = RavenTextures[NonUniformResourceIndex(element)].SampleGrad(RavenSamplers[0], uv, uvX, uvY);
		}
		weight *= picture.a;
		const float3 color = decal.Color.rgb * picture.rgb;
		surface.BaseColor = lerp(surface.BaseColor, color, weight);
		surface.Metallic = lerp(surface.Metallic, 0.0, weight);
		surface.Emissive += color * (decal.Picture.y * weight);
	}
}

#endif
