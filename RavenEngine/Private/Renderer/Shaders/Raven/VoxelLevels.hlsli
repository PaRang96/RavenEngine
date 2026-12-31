// Where the voxel copy's levels lie (docs/GlobalIlluminationDesign.md, T4, G1), from the frame's VoxelLevels alone: each
// level's lowest corner in world metres and its voxel size in W, 0 for a level not filled. Binds nothing, so programs
// that never read a voxel, such as the probe blend, can ask how coarse the copy is somewhere.
#ifndef RAVEN_VOXEL_LEVELS_HLSLI
#define RAVEN_VOXEL_LEVELS_HLSLI

#include "Limits.hlsli"

// The voxel size of the finest filled level holding a point, 0 outside every level.
float RavenVoxelSizeAt(float3 position, float4 levels[RAVEN_VOXEL_LEVELS])
{
	for (uint level = 0; level < RAVEN_VOXEL_LEVELS; ++level)
	{
		const float size = levels[level].w;
		if (size <= 0.0)
			continue;
		const float3 voxel = (position - levels[level].xyz) / size;
		if (all(voxel >= 0.0) && all(voxel < float(RAVEN_VOXEL_RESOLUTION)))
			return size;
	}
	return 0.0;
}

#endif
