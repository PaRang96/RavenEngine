// The specular model every lit surface and the environment passes share (docs/VisualQualityDesign.md, T6): GGX
// distribution, height-correlated Smith visibility and Schlick Fresnel. The split-sum table (BrdfLut.frag.hlsl)
// integrates the same functions RavenShade evaluates, so the two cannot drift.
#ifndef RAVEN_BRDF_HLSLI
#define RAVEN_BRDF_HLSLI

static const float RavenPi = 3.14159265;

// The lowest perceptual roughness shaded: smoother surfaces would turn the sun into a highlight smaller than a
// pixel, which flickers, and alpha = roughness² underflows half precision near zero (Filament's floor).
static const float RavenMinRoughness = 0.045;

// GGX normal distribution.
float RavenDistribution(float noh, float alpha)
{
	const float a2 = alpha * alpha;
	const float d = noh * noh * (a2 - 1.0) + 1.0;
	return a2 / (RavenPi * d * d);
}

// Height-correlated Smith visibility for GGX, which includes the 1 / (4 n.l n.v) of the BRDF.
float RavenVisibility(float nov, float nol, float alpha)
{
	const float a2 = alpha * alpha;
	const float lambdaV = nol * sqrt(nov * nov * (1.0 - a2) + a2);
	const float lambdaL = nov * sqrt(nol * nol * (1.0 - a2) + a2);
	return 0.5 / max(lambdaV + lambdaL, 1.0e-5);
}

// Schlick's weight of the grazing reflectance: how far the reflectance moves from F0 toward 1.
float RavenFresnelWeight(float voh)
{
	return pow(1.0 - voh, 5.0);
}

float3 RavenFresnel(float3 f0, float voh)
{
	return f0 + (1.0 - f0) * RavenFresnelWeight(voh);
}

#endif
