// Developer debug lines (docs/GameServicesDesign.md, FD-32): the vertex color, unlit. Their motion is
// left to the camera, as the value 65504 says (RavenCameraMotion in Raven/Material.hlsli).
struct FragmentOutput
{
	float4 Color : SV_Target0;
	float2 Motion : SV_Target1;
};

FragmentOutput PSMain([[vk::location(0)]] float4 color : COLOR0)
{
	FragmentOutput output;
	output.Color = color;
	output.Motion = float2(65504.0, 65504.0);
	return output;
}
