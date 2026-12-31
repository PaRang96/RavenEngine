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
		// How many surfaces cover each pixel, hidden ones that culling keeps included, as a color scale (V10, T14); occlusion
		// culling leaves out meshes the depth hides (docs/CrowdsDesign.md, section 21).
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
		// The shaded scene lit only by the sky and GI's probes and reflections, without the sun, the local lights and
		// emission: what GI adds where it reaches (T8, G6). Needs the voxel copy.
		Indirect,
		// The shaded scene with the sky's light in place of GI's probes and reflections, to compare with the shaded view;
		// the probes go on updating and the exposure stays as the shaded view left it (T8, G6). Needs the voxel copy.
		WithoutGlobalIllumination,
		// The probe view's spheres coloured by how many frames ago each probe was updated: green now, red 32 frames or
		// more ago (G6). Needs the voxel copy.
		ProbeAge,
		// Each mesh coloured by the LOD it draws (docs/CrowdsDesign.md, CR2): white in full, then green, blue, orange and
		// red for LOD1 to LOD4; dark grey for a mesh without LODs.
		Lods,
		// The probe view's spheres coloured by each probe's placement: grey on its grid point, blue moved away from a
		// surface, red switched off on or inside geometry (docs/GlobalIlluminationDesign.md, GI-G steps 1 and 2). Needs the
		// voxel copy.
		ProbeStates,
	};
}
