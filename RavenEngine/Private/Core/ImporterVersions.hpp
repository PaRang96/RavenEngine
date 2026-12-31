#pragma once

#include <cstdint>

// One version per importer, part of every reload record's key (docs/HotReloadDesign.md, Q4 A+).
// Bump an importer's version whenever its output can change for the same input bytes, so a
// future derived-data cache never reuses an output the current importer would not produce.
// Shader outputs also depend on the toolchain (DXC version and flags); a cache must key on it too.
namespace Raven::ImporterVersion
{
	// 2: JPEG as well (docs/VisualQualityDesign.md, V2).
	inline constexpr std::uint32_t Png = 2;
	// Radiance HDR skies (docs/VisualQualityDesign.md, V4).
	inline constexpr std::uint32_t Sky = 1;
	// Models: 2 adds MikkTSpace tangents and glTF 2.0 (docs/VisualQualityDesign.md, V2), 3 LODs
	// (docs/CrowdsDesign.md, CR2). Part of every stored mesh's key (docs/CrowdsDesign.md, section 24): bump it with any
	// change to what the model decoders, MikkTSpace or the LOD making produce.
	inline constexpr std::uint32_t Fbx = 3;
	// Audio clips and sound events (docs/GameServicesDesign.md, C8).
	inline constexpr std::uint32_t Audio = 1;
	inline constexpr std::uint32_t Scene = 1;
	// Material files (docs/RenderingContentDesign.md, FD-18).
	// 2: the physically based fields (docs/VisualQualityDesign.md, V2).
	inline constexpr std::uint32_t Material = 2;
	// Animation graphs (docs/CharactersDesign.md).
	inline constexpr std::uint32_t AnimationGraph = 1;
	inline constexpr std::uint32_t Project = 1;
	inline constexpr std::uint32_t Hlsl = 1;
	// String tables (docs/UIDesign.md; docs/EditorDesign.md, ED-D).
	inline constexpr std::uint32_t StringTable = 1;
	// Change notices only: the game module builds and verifies its own output.
	inline constexpr std::uint32_t GameSources = 1;
}
