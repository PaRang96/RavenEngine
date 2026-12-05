// Developer debug lines (docs/GameServicesDesign.md, FD-32): the vertex color, unlit. Their motion is
// left to the camera (RavenCameraMotion in Raven/Common.hlsli).
#include "Raven/Common.hlsli"

struct FragmentOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
};

FragmentOutput PSMain([[vk::location(0)]] float4 color : COLOR0)
{
	FragmentOutput output;
	output.Color = color;
	output.Motion = RavenCameraMotion;
	return output;
}
