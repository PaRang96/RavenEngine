// The local lights (docs/VisualQualityDesign.md, V6, V6b): falloff, specular, rect form factors, their shadows and
// the clustered loop. Engine-internal: Raven/Material.hlsli includes it after Shadows.hlsli and the BRDF functions it
// reads; it is not part of the material contract and may change with any step.
#ifndef RAVEN_LOCAL_LIGHTS_HLSLI
#define RAVEN_LOCAL_LIGHTS_HLSLI

// Light from local lights falls off with the square of distance and fades smoothly to nothing at its range
// (the windowing of Karis 2013), so a light's reach can be cut without a visible edge.
float RavenLightFalloff(float distanceSquared, float range)
{
	const float ratio = distanceSquared / (range * range);
	const float window = saturate(1.0 - ratio * ratio);
	return window * window / max(distanceSquared, 1.0e-4);
}

// GGX specular for light from direction l, at roughness alpha.
float3 RavenSpecular(float3 n, float3 v, float3 l, float alpha, float3 f0, float3 energy)
{
	const float3 h = normalize(v + l);
	const float nov = max(dot(n, v), 1.0e-4);
	const float nol = saturate(dot(n, l));
	return RavenDistribution(saturate(dot(n, h)), alpha) * RavenVisibility(nov, nol, alpha) *
		RavenFresnel(f0, saturate(dot(v, h))) * energy;
}

// The irradiance over luminance a surface with normal n at position p receives from a rectangle's corners: the
// polygon's form factor (Lambert), zero for a rectangle behind the surface.
float RavenRectangleIrradiance(float3 p, float3 n, float3 corners[4])
{
	float3 toCorner[4];
	[unroll]
	for (uint i = 0; i < 4; ++i)
		toCorner[i] = normalize(corners[i] - p);
	float sum = 0.0;
	float3 facing = 0.0;
	[unroll]
	for (uint i = 0; i < 4; ++i)
	{
		const float3 a = toCorner[i];
		const float3 b = toCorner[(i + 1) % 4];
		const float3 edge = cross(a, b);
		const float lengthSquared = dot(edge, edge);
		if (lengthSquared < 1.0e-12)
			continue;
		const float3 weighted = acos(clamp(dot(a, b), -1.0, 1.0)) * edge * rsqrt(lengthSquared);
		sum += dot(weighted, n);
		facing += weighted;
	}
	// The corners' winding gives the sign: the vector sum points toward the rectangle as seen from p.
	const float3 toward = toCorner[0] + toCorner[1] + toCorner[2] + toCorner[3];
	if (dot(facing, toward) < 0.0)
		sum = -sum;
	return max(sum * 0.5, 0.0);
}

// How much of a local light reaches a surface past its shadow, 0 to 1 (docs/VisualQualityDesign.md, V6b); 1 for a
// light without one. A point or sphere light's cube face is the major axis from the light; the position moves along
// the geometric normal by a texel or two of the shadow at its distance, more at grazing light, as the sun's does.
float RavenLocalShadow(RavenLightData light, float3 position, float3 geometricNormal, float3 l)
{
	const uint first = asuint(light.Cone.z);
	if (first == 0u)
		return 1.0;
	const float distance = length(position - light.PositionRange.xyz);
	const float grazing = 1.0 - saturate(dot(geometricNormal, l));
	const float3 receiver = position + geometricNormal * (light.Cone.w * distance * RavenShadowNormalOffset(grazing));
	const float3 fromLight = receiver - light.PositionRange.xyz;
	uint tile = first - 1u;
	const uint lightShape = asuint(light.Color.w);
	if (lightShape == RAVEN_LIGHT_POINT || lightShape == RAVEN_LIGHT_SPHERE)
	{
		const float3 axis = abs(fromLight);
		if (axis.x >= axis.y && axis.x >= axis.z)
			tile += fromLight.x < 0.0 ? 1u : 0u;
		else if (axis.y >= axis.z)
			tile += fromLight.y < 0.0 ? 3u : 2u;
		else
			tile += fromLight.z < 0.0 ? 5u : 4u;
	}
	const RavenShadowMatrix matrix = RavenShadowMatrices[tile];
	const float4 clip = matrix.Columns[0] * receiver.x + matrix.Columns[1] * receiver.y + matrix.Columns[2] * receiver.z +
		matrix.Columns[3];
	if (clip.w <= 1.0e-6)
		return 1.0;
	const float3 projected = clip.xyz / clip.w;
	const float2 local = projected.xy * 0.5 + 0.5;
	// Beyond a rect's shadow view its light is unshadowed.
	if (any(local < 0.0) || any(local > 1.0))
		return 1.0;
	const uint perRow = asuint(RavenFrameData.LocalShadows.y);
	const float2 corner = float2(tile % perRow, tile / perRow) * RAVEN_LOCAL_SHADOW_TILE;
	// The filter's texels stay inside the tile; the quality tier chooses the soft filter or the hard one (V10).
	const bool soft = asuint(RavenFrameData.LocalLights.w) != 0u;
	const float reach = soft ? RAVEN_SHADOW_FILTER_REACH : RAVEN_SHADOW_HARD_FILTER_REACH;
	const float2 inside = clamp(local * RAVEN_LOCAL_SHADOW_TILE, reach - 0.5, RAVEN_LOCAL_SHADOW_TILE - reach);
	const uint atlas = asuint(RavenFrameData.LocalShadows.x);
	const float depth = min(projected.z, 1.0);
	if (soft)
		return RavenShadowFilter(atlas, corner + inside - 0.5, RavenFrameData.LocalShadows.zw, depth);
	return RavenShadowFilterHard(atlas, corner + inside - 0.5, RavenFrameData.LocalShadows.zw, depth);
}

// This pixel's cell of the clusters' grid (docs/VisualQualityDesign.md, V6), its index into RavenClusterRanges.
uint RavenCluster(RavenFragmentInput input)
{
	const float viewDepth = RavenViewDepth(input.WorldPosition);
	const uint slice = uint(clamp(log2(max(viewDepth, 1.0e-4)) * RavenFrameData.Clusters.x + RavenFrameData.Clusters.y, 0.0,
		RAVEN_CLUSTER_SLICES - 1.0));
	const uint2 tile = min(uint2(input.Position.xy / RavenFrameData.Clusters.zw),
		uint2(RAVEN_CLUSTER_TILES_X - 1, RAVEN_CLUSTER_TILES_Y - 1));
	return (slice * RAVEN_CLUSTER_TILES_Y + tile.y) * RAVEN_CLUSTER_TILES_X + tile.x;
}

// The local lights of this pixel's cluster (docs/VisualQualityDesign.md, V6): point, sphere, spot and rect, in
// real-world units, the nearest shadowed (V6b). Sphere and rect highlights come from the most representative point on
// the light (Karis 2013; Drobot 2014), with the lobe widened to keep their energy.
float3 RavenLocalLights(RavenFragmentInput input, RavenSurface surface, float3 v, float roughness, float3 f0,
	float3 diffuseColor, float3 energy)
{
	const uint count = asuint(RavenFrameData.LocalLights.x);
	if (count == 0u)
		return 0.0;
	const uint2 range = RavenClusterRanges[RavenCluster(input)].xy;
	const float3 n = surface.Normal;
	const float3 p = input.WorldPosition;
	const float alpha = roughness * roughness;
	const float3 r = reflect(-v, n);
	const float3 geometric = normalize(input.Normal);
	float3 result = 0.0;
	for (uint i = 0; i < range.y; ++i)
	{
		const RavenLightData light = RavenLights[RavenClusterIndices[range.x + i]];
		const float3 toLight = light.PositionRange.xyz - p;
		const float distanceSquared = dot(toLight, toLight);
		const float falloff = RavenLightFalloff(distanceSquared, light.PositionRange.w);
		if (falloff <= 0.0)
			continue;
		const float3 l = toLight * rsqrt(max(distanceSquared, 1.0e-8));
		const uint shape = asuint(light.Color.w);
		if (shape == RAVEN_LIGHT_RECT)
		{
			// Rect: shines from its front only.
			const float3 forward = light.Forward.xyz;
			if (dot(-toLight, forward) <= 0.0)
				continue;
			const float3 right = light.Right.xyz * light.Forward.w;
			const float3 up = cross(light.Right.xyz, forward) * light.Right.w;
			float3 corners[4] = { light.PositionRange.xyz - right - up, light.PositionRange.xyz + right - up,
				light.PositionRange.xyz + right + up, light.PositionRange.xyz - right + up };
			const float window = saturate(1.0 - pow(distanceSquared / (light.PositionRange.w * light.PositionRange.w), 2.0));
			const float shadow = RavenLocalShadow(light, p, geometric, l);
			if (shadow <= 0.0)
				continue;
			const float irradiance = RavenRectangleIrradiance(p, n, corners) * window * window * shadow;
			float3 lit = diffuseColor / RavenPi * irradiance;
			// The highlight: where the reflected ray meets the panel's plane, kept within the panel.
			const float along = dot(forward, r);
			float3 nearest = light.PositionRange.xyz;
			if (along < -1.0e-4)
			{
				const float t = dot(light.PositionRange.xyz - p, forward) / along;
				const float3 hit = p + r * max(t, 0.0) - light.PositionRange.xyz;
				nearest += light.Right.xyz * clamp(dot(hit, light.Right.xyz), -light.Forward.w, light.Forward.w) +
					cross(light.Right.xyz, forward) * clamp(dot(hit, cross(light.Right.xyz, forward)), -light.Right.w, light.Right.w);
			}
			const float3 toNearest = nearest - p;
			const float nearestSquared = max(dot(toNearest, toNearest), 1.0e-6);
			const float3 specularDirection = toNearest * rsqrt(nearestSquared);
			const float area = 4.0 * light.Forward.w * light.Right.w;
			const float equivalentRadius = sqrt(area / RavenPi);
			const float widened = saturate(alpha + equivalentRadius / (2.0 * sqrt(nearestSquared)));
			const float normalization = (alpha * alpha) / max(widened * widened, 1.0e-6);
			const float solidAngle = area * saturate(dot(-specularDirection, forward)) / nearestSquared;
			lit += RavenSpecular(n, v, specularDirection, widened, f0, energy) * saturate(dot(n, specularDirection)) *
				solidAngle * normalization * window * window * shadow;
			result += lit * light.Color.rgb;
			continue;
		}
		const float nol = saturate(dot(n, l));
		if (nol <= 0.0)
			continue;
		float intensity = falloff;
		if (shape == RAVEN_LIGHT_SPOT)
		{
			// Spot: full inside the inner angle, nothing past the outer one, smooth between.
			const float cone = saturate((dot(-l, light.Forward.xyz) - light.Cone.x) * light.Cone.y);
			intensity *= cone * cone;
			if (intensity <= 0.0)
				continue;
		}
		intensity *= RavenLocalShadow(light, p, geometric, l);
		if (intensity <= 0.0)
			continue;
		float3 specularDirection = l;
		float normalization = 1.0;
		float lobe = alpha;
		if (shape == RAVEN_LIGHT_SPHERE && light.Forward.w > 0.0)
		{
			// Sphere: the highlight comes from the point of the ball nearest the reflected ray.
			const float3 centerToRay = dot(toLight, r) * r - toLight;
			const float3 closest = toLight + centerToRay * saturate(light.Forward.w * rsqrt(max(dot(centerToRay, centerToRay), 1.0e-8)));
			specularDirection = normalize(closest);
			lobe = saturate(alpha + light.Forward.w / (2.0 * sqrt(distanceSquared)));
			normalization = (alpha * alpha) / max(lobe * lobe, 1.0e-6);
		}
		const float3 specular = RavenSpecular(n, v, specularDirection, lobe, f0, energy) * normalization;
		result += (diffuseColor / RavenPi + specular) * light.Color.rgb * intensity * nol;
	}
	return result;
}

#endif
