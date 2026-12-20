// How much light a local light gives a point, before shadows (docs/VisualQualityDesign.md, V6): its falloff and a
// rectangle's form factor. Engine-internal, shared by the surfaces' lights (LocalLights.hlsli) and the probes' rays
// (ProbeTrace.comp.hlsl, G4).
#ifndef RAVEN_LIGHT_SHAPES_HLSLI
#define RAVEN_LIGHT_SHAPES_HLSLI

// Light from local lights falls off with the square of distance and fades smoothly to nothing at its range
// (the windowing of Karis 2013), so a light's reach can be cut without a visible edge.
float RavenLightFalloff(float distanceSquared, float range)
{
	const float ratio = distanceSquared / (range * range);
	const float window = saturate(1.0 - ratio * ratio);
	return window * window / max(distanceSquared, 1.0e-4);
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

// A rect light's corners, in order around it.
void RavenRectangleCorners(RavenLightData light, out float3 corners[4])
{
	const float3 right = light.Right.xyz * light.Forward.w;
	const float3 up = cross(light.Right.xyz, light.Forward.xyz) * light.Right.w;
	corners[0] = light.PositionRange.xyz - right - up;
	corners[1] = light.PositionRange.xyz + right - up;
	corners[2] = light.PositionRange.xyz + right + up;
	corners[3] = light.PositionRange.xyz - right + up;
}

#endif
