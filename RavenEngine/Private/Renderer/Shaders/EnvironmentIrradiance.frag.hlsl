// The sky's diffuse light (docs/VisualQualityDesign.md, V4): for each direction a surface can face, the
// cosine-weighted mean of the sky over its hemisphere, so a Lambert surface's light is its color times this.
#include "EnvironmentPass.hlsli"

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float3 normal = RavenEquirectDirection(position.xy / Constants.Target.xy);
	float width;
	float height;
	float levels;
	SourceSize(width, height, levels);
	const float3 upVector = abs(normal.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
	const float3 tangent = normalize(cross(upVector, normal));
	const float3 bitangent = cross(normal, tangent);
	const uint count = uint(Constants.Rotation.z);
	const float texelSolidAngle = 4.0 * EnvironmentPi / (width * height);
	float3 color = 0.0;
	for (uint i = 0; i < count; ++i)
	{
		const float2 xi = Hammersley(i, count);
		const float phi = 2.0 * EnvironmentPi * xi.x;
		const float cosTheta = sqrt(1.0 - xi.y);
		const float sinTheta = sqrt(xi.y);
		const float3 l = tangent * (sinTheta * cos(phi)) + bitangent * (sinTheta * sin(phi)) + normal * cosTheta;
		// Cosine-weighted samples: density cos / pi, so the mean of the radiance is the irradiance over pi.
		const float sampleSolidAngle = EnvironmentPi / (count * max(cosTheta, 1.0e-3));
		const float lod = clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0, levels - 1.0);
		color += SampleSource(l, lod);
	}
	return float4(color / count, 1.0);
}
