#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Assets/AssetRecord.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Renderer/TextureDesc.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	// Asset identity without project records (docs/RenderingContentDesign.md, B0 contract 9, FD-23).
	// Imported files (PNG, FBX, audio) carry a `<file>.ravenasset` sidecar; Raven's own formats
	// (.ravenscene, .ravensound) carry their ID in their header. Development scans the content root;
	// a packaged player reads the index stage-player wrote into its project and never scans.

	// `<file>.ravenasset`, a tolerant text format (docs/DataModelDesign.md, FD-10):
	//   raven-asset 1
	//   id <uuid>
	//   kind texture|mesh|audio
	//   color-space srgb|linear      (textures)
	//   lods off | <size>...         (models: LodSettings; none when the engine decides)
	//   lod-file <n> "<file name>"   (models: LOD n's file beside it, which development writes from the names)
	//   part "<name path>" <uuid>    (models: one per mesh node, FD-23)
	//   skeleton <uuid>              (models with joints: docs/SkeletalAnimationDesign.md, T1)
	//   clip "<name>" <uuid>         (models with joints: one per animation, named as NameClips names them)
	// Unknown keys are skipped with a warning, so later importer settings never break older readers.
	struct SidecarPart
	{
		std::string Path;
		AssetId Id;
	};

	struct Sidecar
	{
		AssetId Id;
		AssetKind Kind = AssetKind::Unknown;
		std::optional<TextureColorSpace> ColorSpace;
		// A model's parts in file order; a part no longer in the file keeps its line, so a rename can be
		// repaired by writing the new name path on it.
		std::vector<SidecarPart> Parts;
		// A model's skeleton, and its clips in file order (Path is the clip's name); like parts, a clip no longer in
		// the file keeps its line.
		std::optional<AssetId> Skeleton;
		std::vector<SidecarPart> Clips;
		// Every mesh of the model takes its setting.
		LodSettings Lods;
	};

	inline constexpr std::string_view SidecarExtension = ".ravenasset";

	RAVEN_API Sidecar ParseSidecar(std::span<const std::byte> bytes, const std::filesystem::path& path);
	RAVEN_API std::string FormatSidecar(const Sidecar& sidecar);
	// The words after `lods`, in a sidecar and in a packaged player's records. Reading throws on anything else: sizes above
	// 0 and at most 1, each smaller than the one before.
	RAVEN_API LodSettings ReadLodSettings(std::istream& input);
	RAVEN_API std::string FormatLodSettings(const LodSettings& settings);
	// A `lods` line's words into `settings`, keeping the files of `lod-file` entries read before it.
	RAVEN_API void ReadLodSizes(std::istream& input, LodSettings& settings);
	// Whether a setting has a `lods` line: off, or a size.
	RAVEN_API bool HasLodSizes(const LodSettings& settings) noexcept;
	// A `lod-file <n> "<name>"` line's words after the key, into `settings`; throws on a malformed or repeated one.
	RAVEN_API void ReadLodFile(std::istream& input, LodSettings& settings);
	// The setting's `lod-file` entries, each followed by `separator`.
	RAVEN_API std::string FormatLodFiles(const LodSettings& settings, char separator);
	// The sidecar beside a source file: `Cube.fbx` -> `Cube.fbx.ravenasset`.
	RAVEN_API std::filesystem::path SidecarPath(const std::filesystem::path& source);

	struct ContentAsset
	{
		AssetId Id;
		AssetKind Kind = AssetKind::Unknown;
		// Relative to the content root.
		std::filesystem::path Source;
		std::optional<TextureColorSpace> ColorSpace;
		// A model part's name path (FD-23); empty for the whole file.
		std::string Part;
		LodSettings Lods;
	};

	struct PartTableUpdate
	{
		Sidecar Updated;
		// New parts that got IDs, and recorded parts the file no longer has.
		std::vector<SidecarPart> Added;
		std::vector<SidecarPart> Missing;
		bool Changed = false;
	};

	// Matches a model file's mesh nodes to its sidecar's part table by name path (FD-23): a known path
	// keeps its ID, a new one gets a new ID, and a recorded part the file lacks is kept and reported. A
	// file with one mesh keeps no table unless it already had one: its own ID is that mesh.
	RAVEN_API PartTableUpdate UpdatePartTable(const Sidecar& sidecar, const std::vector<std::string>& parts);

	struct ClipTableUpdate : PartTableUpdate
	{
		bool AddedSkeleton = false;
		// The sidecar records a skeleton the file no longer has; its line is kept.
		bool MissingSkeleton = false;
	};

	// The same for a model's skeleton and clips (docs/SkeletalAnimationDesign.md, T1): a file with joints gets a
	// skeleton ID and one per clip, derived as parts' are; a file without joints records no clips.
	RAVEN_API ClipTableUpdate UpdateClipTable(const Sidecar& sidecar, bool skeleton, const std::vector<std::string>& clips);
	// A stable asset ID derived from another and a name, in UUIDv4 form: a model's parts, materials and
	// images get the same IDs on every machine that imports the same file (docs/VisualQualityDesign.md, V-E).
	RAVEN_API AssetId DeriveAssetId(AssetId base, std::string_view name);
	// Which LOD of `model` a file beside it holds, by its name: "Knight_LOD2.fbx" is LOD 2 of Knight.fbx. The file is in
	// the model's format (glTF's .gltf and .glb are one), the name before "_LOD" matches exactly, and "_LOD" may be in
	// capitals or not; nothing for any other file.
	RAVEN_API std::optional<std::uint32_t> LodFileLevel(const std::filesystem::path& model, const std::filesystem::path& file);

	// Whether a model file holds another model's LOD rather than a model of its own: a model of its name without the
	// "_LOD<n>" sits beside it.
	RAVEN_API bool IsLodFile(const std::filesystem::path& file);

	// Reads the model file beside the sidecar and writes the sidecar when its table or LOD files change; the report
	// lines name every added and missing part.
	RAVEN_API PartTableUpdate ImportModel(const std::filesystem::path& source, std::vector<std::string>& report);
	// Repairs a rename (FD-23): the part recorded at `from` takes the name path `to`, which the file must
	// have, so references to its ID keep working; a line the importer added for `to` is dropped with its
	// new ID. Returns the report line.
	RAVEN_API std::string RenamePart(const std::filesystem::path& source, const std::string& from, const std::string& to);

	struct ContentIndex
	{
		// Sorted by source path.
		std::vector<ContentAsset> Assets;
		// Orphans, duplicates, files without an ID: logged by the caller, never fatal.
		std::vector<std::string> Problems;
	};

	// Every asset under `root`. With `createSidecars` (development), an imported file without a
	// sidecar gets one with a new ID, and the second of two sidecars sharing an ID (a copied file)
	// gets a new ID written back; otherwise both are only reported.
	RAVEN_API ContentIndex ScanContent(const std::filesystem::path& root, bool createSidecars);

	// What the scan reads, as bytes that change whenever an asset file appears, disappears or
	// changes: the reload service compares them on its audit, so new and edited sidecars reload
	// live without a watch per file (docs/HotReloadDesign.md, H1).
	RAVEN_API std::vector<std::byte> ContentFingerprint(const std::filesystem::path& root);
}
