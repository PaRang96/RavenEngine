// The sky behind the scene (docs/VisualQualityDesign.md, V4), drawn where nothing else is: a photograph,
// turned and scaled to cd/m², or the computed sky with the sun's disc. Exposed like every lit surface; its
// motion is the camera's. The scene's height fog lies over it (V7).
#include "Environment.hlsli"
#include "Fog.hlsli"
#include "Raven/Common.hlsli"

// The frame, for the fog between the camera and the sky (V7).
[[vk::binding(0, 1)]] ConstantBuffer<RavenFrameRecord> RavenFrameData;

struct SkyConstants
{
	// From clip space to a world direction: the inverse of the camera's projection and rotation.
	float4 ClipToDirection[4];
	// x: the sky image's bindless element (asuint); y: its scale to cd/m²; z: unused; w: exposure.
	float4 Source;
	// x, y: cosine and sine of the turn from world azimuth to the image's; z: cosine of the sun's angular radius;
	// w: the sun disc's luminance in cd/m², 0 for none.
	float4 Rotation;
	// xyz: toward the sun; w: one over the render width.
	float4 Sun;
	// rgb: the sun's color at luminance 1; w: one over the render height.
	float4 SunColor;
};
[[vk::push_constant]] SkyConstants Constants;

struct SkyOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
};

SkyOutput PSMain(float4 position : SV_Position)
{
	const float2 clip = position.xy * float2(Constants.Sun.w, Constants.SunColor.w) * 2.0 - 1.0;
	const float4 far = Constants.ClipToDirection[0] * clip.x + Constants.ClipToDirection[1] * clip.y +
		Constants.ClipToDirection[2] * 0.5 + Constants.ClipToDirection[3];
	const float3 direction = normalize(far.xyz / far.w);
	const float c = Constants.Rotation.x;
	const float s = Constants.Rotation.y;
	const float3 turned = float3(c * direction.x - s * direction.y, s * direction.x + c * direction.y, direction.z);
	float3 radiance = RavenSampleEquirect(asuint(Constants.Source.x), turned, 0.0) * Constants.Source.y;
	// The computed sky's sun: a disc, darker toward its rim.
	const float cosine = dot(direction, Constants.Sun.xyz);
	if (Constants.Rotation.w > 0.0 && cosine > Constants.Rotation.z)
	{
		const float rim = saturate((cosine - Constants.Rotation.z) / (1.0 - Constants.Rotation.z));
		radiance += Constants.SunColor.rgb * Constants.Rotation.w * (0.4 + 0.6 * sqrt(rim));
	}
	SkyOutput output;
	const float3 sky = RavenApplyFog(RavenFrameData, radiance * Constants.Source.w, RavenFrameData.CameraPosition.xyz, direction,
		RavenFogSkyDistance);
	output.Color = float4(sky, 1.0);
	output.Motion = RavenCameraMotion;
	return output;
}
