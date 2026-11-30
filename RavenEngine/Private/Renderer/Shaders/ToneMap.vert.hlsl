// The output pass's full-screen triangle (docs/VisualQualityDesign.md, T4): three vertices from the
// vertex index cover the whole target, with no vertex input.

struct ToneMapVertex
{
	float4 Position : SV_Position;
};

ToneMapVertex VSMain(uint vertex : SV_VertexID)
{
	const float2 corner = float2((vertex << 1) & 2, vertex & 2);
	ToneMapVertex output;
	output.Position = float4(corner * 2.0 - 1.0, 0.0, 1.0);
	return output;
}
