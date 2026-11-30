// The computed sky (docs/VisualQualityDesign.md, V4): a clear atmosphere's radiance in every direction, in
// cd/m², for the sun the scene sets. The scene gives the sun's illuminance at the ground, after the air has
// dimmed it, so the sun above the atmosphere is that much brighter. The sun's disc is left out; the scene's sun
// lights with it directly.
#include "EnvironmentPass.hlsli"

float4 PSMain(float4 position : SV_Position) : SV_Target0
{
	const float3 direction = EnvironmentDirection(position.xy / Constants.Target.xy);
	const float3 sun = Constants.Sun.xyz;
	const float throughAir = max(dot(AtmosphereGroundSun(sun), float3(0.2126, 0.7152, 0.0722)), 0.02);
	const float3 radiance = AtmosphereRadiance(direction, sun) * (Constants.Sun.w / throughAir) * Constants.SunColor.rgb;
	// Half precision holds up to 65504.
	return float4(min(radiance, 60000.0), 1.0);
}
