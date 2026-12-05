// One level of the reflection map (docs/VisualQualityDesign.md, V4): the sky as a surface of this roughness
// reflects it, from GGX samples around each direction (split-sum, Karis 2013), each read from the level of
// detail that covers its share of the lobe (filtered importance sampling).
#include "EnvironmentPass.hlsli"

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float3 normal = RavenEquirectDirection(position.xy / Constants.Target.xy);
	float width;
	float height;
	float levels;
	SourceSize(width, height, levels);
	const float roughness = Constants.Source.w;
	if (roughness < 1.0e-3)
		return float4(SampleSource(normal, max(log2(width / Constants.Target.x), 0.0)), 1.0);
	const float alpha = roughness * roughness;
	const uint count = uint(Constants.Rotation.z);
	const float texelSolidAngle = 4.0 * EnvironmentPi / (width * height);
	float3 color = 0.0;
	float weight = 0.0;
	for (uint i = 0; i < count; ++i)
	{
		const float3 h = ImportanceSampleGgx(Hammersley(i, count), alpha, normal);
		const float3 l = 2.0 * dot(normal, h) * h - normal;
		const float nol = saturate(dot(normal, l));
		if (nol <= 0.0)
			continue;
		// With the view along the normal, the sample's density is D / 4.
		const float pdf = RavenDistribution(saturate(dot(normal, h)), alpha) * 0.25;
		const float sampleSolidAngle = 1.0 / (count * pdf + 1.0e-6);
		const float lod = clamp(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, 0.0, levels - 1.0);
		color += SampleSource(l, lod) * nol;
		weight += nol;
	}
	return float4(color / max(weight, 1.0e-6), 1.0);
}
