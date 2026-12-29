#include "GpuScene.hlsli"

// Writes changed records from the frame's upload ring into a resident buffer (docs/GpuDrivenDesign.md, G2), eight
// threads per record, one per 16 bytes: 128-byte object records, or 64-byte placements (docs/CrowdsDesign.md, section 18).
[[vk::binding(RAVEN_SCENE_OBJECT_BYTES, 0)]] RWByteAddressBuffer ObjectBytes;
[[vk::binding(RAVEN_SCENE_UPLOAD, 0)]] ByteAddressBuffer Upload;
[[vk::binding(RAVEN_SCENE_PLACEMENT_BYTES, 0)]] RWByteAddressBuffer PlacementBytes;

struct ScatterConstants
{
	// Byte offsets in the upload ring: one uint slot per record, then the records.
	uint SlotOffset;
	uint RecordOffset;
	uint RecordCount;
	// RAVEN_SCATTER_* (Raven/Limits.hlsli): which records.
	uint Kind;
};

[[vk::push_constant]] ScatterConstants Scatter;

[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
	const uint record = id.x >> 3;
	const uint quarter = id.x & 7u;
	if (record >= Scatter.RecordCount)
		return;
	const uint slot = Upload.Load(Scatter.SlotOffset + record * 4u);
	if (Scatter.Kind == RAVEN_SCATTER_PLACEMENTS)
	{
		if (quarter < 4u)
			PlacementBytes.Store4(slot * 64u + quarter * 16u, Upload.Load4(Scatter.RecordOffset + record * 64u + quarter * 16u));
		return;
	}
	const uint4 value = Upload.Load4(Scatter.RecordOffset + record * 128u + quarter * 16u);
	ObjectBytes.Store4(slot * 128u + quarter * 16u, value);
}
