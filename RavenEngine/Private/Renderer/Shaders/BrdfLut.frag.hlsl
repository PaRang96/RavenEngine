// The split-sum table (docs/VisualQualityDesign.md, V4): for the view angle (u) and roughness (v), the scale
// and bias the reflection map's color takes as F0 * x + y, integrated over GGX with the height-correlated
// Smith visibility RavenShade uses (Karis 2013).
#include "Environment.hlsli"

struct LutConstants
{
	float2 Size;
	float SampleCount;
	float Padding;
};
[[vk::push_constant]] LutConstants Constants;

float2 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float2 uv = position.xy / Constants.Size;
	const float nov = max(uv.x, 1.0e-3);
	const float roughness = clamp(uv.y, RavenMinRoughness, 1.0);
	const float alpha = roughness * roughness;
	const float3 v = float3(sqrt(1.0 - nov * nov), 0.0, nov);
	const uint count = uint(Constants.SampleCount);
	float2 result = 0.0;
	for (uint i = 0; i < count; ++i)
	{
		const float3 h = ImportanceSampleGgx(Hammersley(i, count), alpha, float3(0.0, 0.0, 1.0));
		const float3 l = 2.0 * dot(v, h) * h - v;
		const float nol = saturate(l.z);
		const float noh = saturate(h.z);
		const float voh = saturate(dot(v, h));
		if (nol <= 0.0)
			continue;
		// BRDF times cosine over the sample's density D * NoH / (4 VoH).
		const float weight = RavenVisibility(nov, nol, alpha) * 4.0 * voh * nol / max(noh, 1.0e-5);
		const float fresnel = RavenFresnelWeight(voh);
		result += float2((1.0 - fresnel) * weight, fresnel * weight);
	}
	return result / count;
}
