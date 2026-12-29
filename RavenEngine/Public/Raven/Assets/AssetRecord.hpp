#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Renderer/MeshLod.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace Raven
{
	// Where an asset's contents are (docs/RenderingContentDesign.md, FD-22). Assets a scene preloads are
	// Ready; an ID first used at runtime loads on a worker, and its holders draw a placeholder until then.
	enum class AssetLoadState : std::uint8_t
	{
		Ready,
		Loading,
		// The background load failed; the asset keeps its placeholder until its scene reloads.
		Failed,
	};

	enum class AssetKind : std::uint8_t
	{
		Unknown = 0,
		Texture = 1,
		Model = 2,
		Mesh = 3,
		Material = 4,
		Skeleton = 5,
		Animation = 6,
		Shader = 7,
		Scene = 8,
		Audio = 9,
		// A sound-event asset (.ravensound): clips plus how they play (docs/GameServicesDesign.md, C8).
		Sound = 10,
		// A TrueType or OpenType font (docs/UIDesign.md, AA2-MEDIA-05).
		Font = 11,
		// A high-dynamic-range sky photograph (.hdr) that lights a scene (docs/VisualQualityDesign.md, V4).
		Sky = 12,
		// An animation graph (.ravenanim): a character's states, blends and transitions (docs/CharactersDesign.md).
		AnimationGraph = 13
	};

	struct AssetRecord
	{
		AssetId Id;
		AssetKind Kind = AssetKind::Unknown;
		// Content-relative source path; registration does not read the file.
		std::filesystem::path SourcePath;
		// Which asset of its file this is: a model part's name path (docs/RenderingContentDesign.md, FD-23), or
		// an animation's clip name (docs/SkeletalAnimationDesign.md, T1), as the sidecar records them. Empty for
		// the whole file, and for a model's skeleton.
		std::string Part;
		// A mesh's; its model's setting.
		LodSettings Lods;
	};
}
