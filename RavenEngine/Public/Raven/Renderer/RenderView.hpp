#pragma once

#include <cstdint>

namespace Raven
{
	// How lit meshes are drawn (docs/HotReloadDesign.md, H3). Debug views draw the same
	// GPU-culled commands with another shader; textured and transparent draws are unchanged.
	enum class RenderView : std::uint8_t
	{
		// Materials and lighting.
		Shaded,
		// Base color only, without lighting.
		Unlit,
		// World-space normals mapped to color.
		Normals,
		// Shaded, with triangle edges drawn over it. Needs the fillModeNonSolid device feature.
		Wireframe,
		// Shaded, tinted by the sun's shadow cascade that shades each pixel: red, green, blue, yellow
		// (docs/VisualQualityDesign.md, T8, T14).
		ShadowCascades,
		// The ambient occlusion each surface receives, white open and black closed (V7, T14).
		AmbientOcclusion,
		// The surface's roughness and metalness after its maps and decals, black 0 and white 1 (V10, T14).
		Roughness,
		Metallic,
		// How many surfaces cover each pixel, hidden ones included, as a color scale (V10, T14).
		Overdraw,
		// The voxel copy GI traces through, each voxel's colour shaded by its face (docs/GlobalIlluminationDesign.md,
		// T8, G1). Needs the fragmentStoresAndAtomics device feature.
		Voxels,
		// The shaded scene with GI's probes drawn as small spheres, each lit by the light it holds (T8, G2). Needs the
		// voxel copy.
		Probes,
		// The light each surface reflects, before its own Fresnel and colour: the glossy reflections traced through the
		// voxel copy, the probes' light on rough surfaces, the sky where neither reaches (G5). Needs the voxel copy.
		Reflections,
	};
}
