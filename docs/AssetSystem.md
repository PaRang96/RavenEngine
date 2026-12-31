# Common asset identity and runtime reuse

Current status as of 2026-11-19: SceneProject loads a versioned file-backed catalog and scene list, and AssetStore shares scoped resources with generation-checked handles and GPU-safe release. Both samples use this path. [SceneWorkflow.md](SceneWorkflow.md) defines the metadata format, source roots, automatic scene/catalog editing, ownership and current validation. AssetResources remains the legacy pinned service described below. Earlier validation records remain historical evidence; general import dependencies, multi-object FBX identities and broader scene serialization remain open.

## Identity and types

`AssetId` in [AssetId.hpp](../RavenEngine/Public/Raven/Assets/AssetId.hpp) is a 16-byte UUIDv4 in standard byte order. The default value is nil and `IsValid()` returns false. `Generate()` uses operating-system random bytes to create a UUIDv4 and propagates failures from the random provider. It does not fall back to time or counters.

`Parse(std::string_view)` accepts exactly 36 characters in UUIDv4 format, with either case for hexadecimal digits. It rejects invalid lengths, separators, characters, versions, variants, and nil with `std::invalid_argument`. Restricting IDs to UUIDv4 is the current asset identity policy. `ToString() const` returns the canonical lowercase string; it can also format nil for diagnostics. Generate an ID once when registering an asset and preserve it afterward. Asset identity is separate from a source-content hash.

`AssetRef<T>` in [AssetRef.hpp](../RavenEngine/Public/Raven/Assets/AssetRef.hpp) is a typed value containing a UUID. It neither loads nor owns resources. `TextureAsset`, `ModelAsset`, `MeshAsset`, `MaterialAsset`, `SkeletonAsset`, `AnimationAsset`, `ShaderAsset`, and `SceneAsset` are currently forward declarations that distinguish reference types; they do not imply implemented data types or loaders. For example, passing `AssetRef<MeshAsset>` to texture loading does not compile. The catalog also checks the actual type of IDs read from stored data.

## Catalog

[AssetCatalog.hpp](../RavenEngine/Public/Raven/Assets/AssetCatalog.hpp) stores IDs, `AssetKind`, and Content-relative paths. Its public interface is separated from its internal containers and implementation. Registration, lookup, first load, and GPU publication run on the application/rendering thread. The PNG watch worker reads and decodes independently of the catalog. Concurrent UUID generation was validated separately.

- `Register(const AssetRecord&)` registers general asset metadata. Textures require color-space settings and must use the dedicated overload.
- `Register(const TextureAssetDesc&)` registers a texture path and its Linear/SRGB setting.
- `Get(const AssetId&) const` retrieves metadata for any supported asset kind.
- `GetTexture(AssetRef<TextureAsset>) const` checks the registered type and returns the texture description.

Individual Register entries are immutable. SceneProject replaces a complete validated catalog through Swap. Duplicate IDs are rejected even when their metadata matches. A failed registration leaves existing entries unchanged. Lookup references survive further registrations, but expire at Swap, move assignment or destruction. SceneProject swaps the complete validated catalog at a host publication boundary; callers copy metadata they need to retain. Missing IDs produce `std::out_of_range`; nil IDs and type/registration errors produce `std::invalid_argument`.

Paths are checked with the existing `Paths::GetContentPath` policy for rooted paths and parent-directory escape, then stored in normalized relative form. Empty paths, embedded null characters, and paths without filenames are rejected. Physical symlinks are not resolved, and Windows case aliases are not merged. Registration neither reads the file nor checks whether it exists, keeping metadata registration separate from loading.

Mesh and texture entries are resolved through `AssetStore` leases. Model and material entries currently provide metadata. FBX sub-asset relationships and reimport mapping remain open.

## Asset kinds (2026-11-26)

Everything the engine knows per asset kind is one row of `Private/Assets/AssetKinds.hpp` (review amendment, CQ-DATA-01): the display name, the `Project.ravenproject` keyword, the accepted source extensions, the `AssetRef` field tag, and whether a scene reference to it is a load dependency. The project reader and writer, the catalog, the source-type check and the decoders' extension helper read it. One scan, `ForEachAssetRef` with `ExpandSoundClips` (`Private/Assets/AssetDependencies.cpp`), gives both the scene load's leases and `stage-player`'s copy list, so the editor and a staged player can no longer disagree about what a scene needs; an ID referenced under two kinds fails both. A new kind (B2 materials, B4 shaders, B7 model sub-assets, fonts) is one row. A kind with no source extensions fails the project check by name instead of being taken for a scene. Checked: `stage-player` output for Samples (six scenes) and Arena is byte-identical before and after.

## Content trust (2026-11-26)

Delegated (business alignment and expandability; AA2-MEDIA-02). v1 game content is trusted author input: it is bounded but not sandboxed. Every decoder bounds its output before it allocates: images and FBX meshes by their header limits, audio by `MaxClipSeconds` and `MaxDecodedAudioBytes` (128 MiB of decoded samples) in `Private/Audio/AudioClip.hpp`. Mods or user-generated content would need their own owner decision on scope.

## Runtime resource service

The migrated sample path uses [AssetStore](../RavenEngine/Public/Raven/Assets/AssetStore.hpp). Its weak cache shares resources by UUID while host-owned AssetLease values keep them live. Scene owns its acquired leases; the last owner stops the watcher and releases the managed mesh/texture or PCM clip. SceneProject validates source paths against its explicit root, including physical escapes and source existence. References written by game code at runtime go through `Scene::TryUseAsset` (2026-11-24): a nil or unregistered ID, a wrong kind or a missing file returns null and logs once per asset, so a material samples the white texture and a sprite is skipped. Decode and GPU failures still throw. The placeholder stays until the material or sprite changes again. *Since M6B's B6 (2026-11-28), an ID the scene does not hold yet loads in the background ([RenderingContentDesign.md, B6](RenderingContentDesign.md#b6--runtime-only-assets-load-in-the-background-2026-11-28)): `AssetStore::Request` returns a Loading lease at once, a worker decodes the file, and `ApplyReloads` publishes it between frames; a failed decode is logged once and keeps the placeholder. Scene loads still preload every reference before the scene starts.* Since LOD layer 1 (2026-12-31, [CrowdsDesign.md, section 23](CrowdsDesign.md#23-lod-layers-1-and-2-2026-12-31)), they start every reference on the workers first with `AssetStore::Prefetch` and then wait for each in turn, so a scene's files decode side by side; a mesh whose scene waits for it makes its LODs on the frame workers too. See [scene/resource ownership](SceneWorkflow.md#scene-and-resource-ownership).

### The removed pinned service (2026-11-27)

`AssetResources`, a synchronous service that kept textures and meshes for the whole renderer lifetime, was removed in M6B's contract window (AA2-CORE-04), together with the `VulkanContext` entry points only it used (`CreateMesh`, `CreateMeshHandle`, `ReplaceMesh`, `CreateTexture`, `ReplaceTexture`, `ReplaceTexturedFragment` and the camera-only `DrawFrame` overloads) and the `PngFileWatch` class. Nothing called them outside their own files, and keeping a second asset entry point would have meant keeping two texture-replacement paths correct through M6B's upload batch. `AssetStore` and its leases are the only runtime asset path.

Cache nodes are allocated before GPU creation. If file reading, decoding, or upload fails, the node is removed and the exception propagates, allowing a retry. `VulkanContext` owns the texture objects and descriptor sets. Returned references remain valid until renderer shutdown. Destroying the resource service does not release its GPU textures. The catalog and renderer must outlive the service.

Loading uses the default image options ([ImageLoading.md](ImageLoading.md)). The first successful decode retains the development-build warning for non-power-of-two (NPOT) images; cache hits do not repeat it. Release builds do not emit that warning. The catalog defines the path and color-space settings; the loading API does not accept an alternative description that could override them.

## Static FBX meshes

The Windows Perspective sample loads [Cube.fbx](../Content/Meshes/Cube.fbx) and [Sphere.fbx](../Content/Meshes/Sphere.fbx) through AssetResources::LoadMesh. Run the sample with --perspective. CMake stages the FBX files under Content/Meshes beside the executable. Each file has a stable mesh asset UUID. The orange cube and the floor share one cached MeshHandle, and the cyan sphere uses another. Entity transforms and tints belong to the existing ECS components.

Both fixtures were exported with Blender 5.2.3 LTS as selected mesh objects, with -Z forward, +Y up, metric scene units, and linear preview vertex colors. The cube is one meter per side and the UV sphere has a one-meter diameter with 16 segments and 8 rings. The import path uses the vendored [ufbx release](../ThirdParty/ufbx/README.md) to convert axes and units to Raven's right-handed Z-up meter convention. It applies the FBX mesh node transform, triangulates polygons, and preserves outward winding under reflection. Linear RGB vertex colors, normalized normals and UVs feed the mesh pipeline. Missing colors use white, missing normals are generated, and normal/UV seams survive deduplication. Level records assign ECS material values. See [mesh materials and scene lighting](MeshMaterials.md).

The importer accepts one static mesh object per FBX and checks the existing 16-bit index limit. *Since M6B's B7 (2026-11-28), a file may hold several mesh nodes: its own ID draws them merged, and each node is a part with its own ID from the sidecar's part table ([RenderingContentDesign.md, B7](RenderingContentDesign.md#b7--models-with-parts-2026-11-28)); indices are 32-bit since M2.* Material assignment comes from the level file. *Skeletons, skins and clips are read since A1 (2026-12-20, [below](#skeletons-and-clips-2026-12-20)).* Initial loads are synchronous and cached for the renderer's lifetime. Startup and reload both pass bounded file bytes to the same private FBX decoder, which returns Raven vertex and index arrays. Only the decoder implementation uses ufbx types.

**Model limits (owner decision Q1, 2026-12-02).** FBX and glTF models share one triangle limit, 16,777,216 (16M) per model file, so the same model loads in either format. The model file itself (`.fbx`, `.gltf`, or `.glb` with its embedded buffers) may be up to 64 MiB, and each external `.bin` buffer of a `.gltf` up to 1 GiB. A model at the triangle limit takes about 2.9 GB of memory while its mesh is made. *Since 2027-01-01 a mesh is made once per machine and kept ([below](#made-meshes-are-kept-2027-01-01)); packaged games ship their meshes made, and decode only skeletons and clips at load.* The limits are `MaxModelTriangles`, `MaxModelFileBytes` and `MaxModelBufferBytes` in `Private/Assets/ModelFile.hpp`.

Windows x64-debug and x64-release built and captured both meshes in the Perspective sample with Vulkan synchronization validation enabled. A geometry probe checked 12 cube triangles and 224 sphere triangles, outward winding, and one-meter bounds. A cache probe verified same-ID handle reuse and retry after a malformed FBX was restored. Local logs and captures are under ignored out/validation/fbx/. Native macOS and Linux were not run.

## Live Perspective mesh reload

Build a Windows preset once and launch from the repository root.

~~~powershell
.\out\build\x64-debug\RavenEngine\RavenEngine.exe --perspective --watch-mesh
~~~

Press G to swap the two object entities' mesh handles. Press it again to restore them. The floor keeps its original handle. G also works in Perspective without file watching. (It was F6 until C7's developer preview key took F6 over; the swap is a mapped game action since 2026-11-26.)

Export a single mesh object from Blender to either source FBX under `Content/Meshes`. With mesh development watching enabled, initial geometry and subsequent saves use the configured source Content root. Ordinary runs use staged FBX beside the executable. The startup log shows the absolute source paths being watched. Exporting box geometry over `Sphere.fbx` updates entities using that asset. Exporting sphere geometry over `Cube.fbx` updates both the box and the floor when their original assignments are active.

The worker waits for settled file bytes, decodes them, and drops a result superseded during decoding. Between frames, the rendering thread publishes the new vertex buffer, index buffer, index count, and local bounds behind the same handle and mesh object. Each frame keeps the mesh data it recorded until its fence signals. A bad or missing file or a failed buffer allocation leaves the last good mesh active.

Windows Debug and Release frame captures verified F6, separate source replacements, shared consumers, burst saves, and recovery from invalid and missing files with Vulkan synchronization validation enabled. A native renderer probe checked that 51 replacements preserved the original handle and object and that old buffers were released after the two submitted frame slots completed. The probe also forced index buffer memory allocation to fail after vertex buffer creation and verified that the previous geometry survived and a subsequent replacement succeeded.

Across 12 saves per preset without the screenshot layer, save to present took 138–187 ms in Debug (168 ms median) and 135–187 ms in Release (156 ms median). The longest replacement frame took 26.7 ms in Debug and 26.6 ms in Release, measured from the start of the sample frame through the present call. Local evidence is under ignored `out/validation/live-mesh/`.

## Samples and batching

The engine game session owns the SceneProject of the running game root (before M6A, each sample client owned a SampleAssets adapter). UUID/type/path/settings and ordered scene records come from `Games/<Name>/Content/Project.ravenproject`; the adapter retains only explicit leases for the 3D diagnostic quads. Scenes acquire their own dependencies through AssetStore. UUIDs are never regenerated at startup. Host clients, projects and their leases are destroyed before the renderer.

The samples use the same draw and batching paths for initial and reloaded assets. The asset cache ensures requests for the same ID use the same texture object. Current batching combines adjacent draws using the same mesh and texture within one pass while preserving transparent ordering. A shared FBX file ID alone does not cause its contents to render in one draw.

## ECS and subsequent asset work

The Windows samples retain GameInstance and Registry during game DLL replacement. The DLL updates the Orthographic sprite's Transform and the opt-in Perspective camera's pose and FOV. Transform/StaticMesh drives Perspective colored geometry, and Transform/Sprite drives Orthographic through the catalog/cache and one shared quad. Both samples select ECS cameras. The [gameplay reload checks](EngineModules.md#windows-gameplay-hot-reload-validation) verified that submitted geometry and cached texture objects retain their identity across replacements. Scene owns each level's entities, selected camera, bindings and resource leases. The host retains the project and shared quad across changes; managed resources retire when the last owner leaves.

The reload sample keeps renderer, OrthographicSample and SampleAssets initialization in the retained host. Game-code replacement does not reconstruct the client/cache or allocate replacement mesh/texture resources. The host also retains the wall watcher and its current texture across a game-code reload. See [EngineModules.md](EngineModules.md).

The [Orthographic level files](EngineModules.md#file-authored-orthographic-levels) reference registered texture IDs. Level validation checks the catalog and texture files before switching. An already loaded resource keeps its last good contents when a source disappears; new scene acquisition still validates required source existence. Both supported codecs now switch resource sets through persistent metadata, generation-checked handles and GPU-safe retirement; broader scene schemas remain future work.

## Live Courtyard wall reload

Build the Windows preset once. From the repository root run:

~~~powershell
.\out\build\x64-debug\RavenEngine\RavenEngine.exe --game --watch-wall
~~~

Use the corresponding path under x64-release for Release. Press F4 to enter Courtyard. Edit and save [Content/Textures/CourtyardWall.png](../Content/Textures/CourtyardWall.png) in the configured source Content root. The watcher logs the absolute path independently of the launch directory. Source Content supplies both the initial wall and subsequent saves in this development mode; missing required sources reject loading instead of falling back to a staged baseline. Use --watch-game to enable automatic game builds and live scene/project editing as well. See [complete commands and roots](SceneWorkflow.md#complete-launch-commands).

The wall keeps its sRGB catalog entry and UUID 638a4a91-4e75-4c27-ae9d-b7f8026cf043. The worker polls file contents at 40 ms intervals and waits for 100 ms of stability before validating PNG chunks and decoding. It hands off the latest decoded image. A bad or missing save logs a diagnostic and leaves the current wall visible. Saving a valid file again recovers automatically. GPU upload runs on the rendering thread before draw collection. The candidate upload fence covers earlier draws on the same graphics queue. Raven then rewrites the existing descriptor, swaps the native image resources behind the same texture reference, and destroys the superseded image, view, sampler, and memory. A failed upload leaves the current binding and image intact. F3, F4, and compatible game DLL replacement reuse the cached texture and watcher.

### Windows verification

Stock Debug and Release captures verified changed wall pixels during play and after a win. The stock tests exercised truncated and missing saves, recovery by rename, F3, F4, and saving while minimized. The focused state probe checked player and courier poses, courier velocity, selected camera, retained outcome, texture reference and descriptor identity, and rollback after a rejected upload. A Debug run from the repository root used --watch-game --watch-wall and applied a game speed edit and a wall edit during the same attempt. Both source files were restored. The PNG worker probe also covered checksum corruption, oversized input, and rapid saves.

Vulkan API traces covered 75 timed replacements per preset with core and synchronization validation enabled. The wall used one of three descriptor sets throughout. Each run peaked at four texture samplers including the in-flight candidate. The trace returned to zero live images, views, samplers, and descriptor pools at shutdown. Resource counts stayed bounded across the run.

| Windows build | Live save to first present, median / worst | Save, build, relaunch to observed wall, median / worst | Longest reload frame work | Upload and publication, median / worst |
| --- | ---: | ---: | ---: | ---: |
| x64-debug | 186.3 / 217.8 ms | 3.48 / 3.84 s | 38.1 ms | 29.9 / 37.7 ms |
| x64-release | 187.8 / 208.4 ms | 3.17 / 3.44 s | 36.6 ms | 29.8 / 36.4 ms |

Live timing used 14 edits per preset on an RTX 3070 Ti Laptop GPU. It measures from a completed file replacement to the successful Vulkan present call and excludes the screenshot and API dump layers. Frame work is measured from the start of the sample draw callback through present. Upload time includes the synchronous fence wait. The five relaunch trials per preset measure until the expected pixel is observed in a screenshot and include capture overhead. Separate live capture runs verified the pixels and showed substantial overhead from the LunarG screenshot layer. Logs, scripts, and timings are under ignored out/validation/live-texture/.

The Courtyard validation above covers its wall PNG. The material service now supports one worker per used texture ID, as recorded in [mesh materials](MeshMaterials.md). The current synchronous upload can exceed one frame budget. Generalized asset watching and native macOS and Linux verification remain open. See [Courtyard shader reload](EngineModules.md#live-courtyard-shader-reload) for the separate Windows shader workflow.

## Platform integration

UUID layout, parsing, and formatting use shared C++20 code. The only new platform hook is private [PlatformRandom.hpp](../RavenEngine/Private/Platform/PlatformRandom.hpp).

```cpp
namespace Raven::Platform
{
	void FillRandomBytes(std::span<std::uint8_t> bytes);
}
```

Fill the complete buffer with secure operating-system random bytes or throw. Windows uses `BCryptGenRandom` and the system `bcrypt` library. macOS/Linux implementation and native verification belong to their platform contributors and have not been added here. Without this hook, those platforms cannot complete the link for `AssetId::Generate`. See [PlatformHandoff.md](PlatformHandoff.md).

## Validation recorded on 2026-10-11

Windows Debug/Release builds, public DLL clients, and independent `/W4 /WX` compilation of seven public asset headers passed. The four new asset/random implementation sources also passed `/W4 /WX`, excluding the existing intentional alignment-padding warning in math types. Each configuration passed 3,417 checks and submitted 25 real frames. Function/member-pointer checks verified declarations, arguments, returns, and const contracts. All 24 existing DLL exports were preserved and 12 asset exports were added.

Four threads generated 1,024 UUIDs to check version/variant bits, parsing/formatting round trips, and duplicate absence within the sample. This is not a proof of absolute uniqueness. A separate temporary probe injected random-provider failure and verified exception propagation. Catalog checks covered preservation after duplicates/conflicts, type errors, invalid paths/color spaces, Unicode, retry after failed registration, and stable lookup references.

Public GPU clients verified repeated requests, cache use after source deletion, retry after repairing missing/corrupt files, separation by ID/color space, valid renderer references after service destruction, resource separation across renderer contexts, and rejection of draws using the wrong context. Debug API traces recorded only the intended eight texture resources and eight bindings, with no growth from hundreds of cache hits.

Batching traces showed 257 opaque and four transparent instances submitted as two indexed draws in each of 24 frames, with one offscreen instance excluded. A separate frame checking reference validity after service destruction used one draw. Core and submit-time synchronization validation reported no warnings/errors. The intentional NPOT warning appeared once in Debug and zero times in Release.

Computer use verified texture display and F1 order switching in both actual Debug samples, perspective maximization, and orthographic wheel zoom. Both samples exited normally with clean validation logs. Evidence is under `out/validation/assets/`; test code exists only in ignored temporary paths. No CTest targets or tracked test files were added.

## glTF models and JPEG textures (2026-11-30)

M8's V2 ([VisualQualityDesign.md](VisualQualityDesign.md#v2--physically-based-materials-2026-11-30)) adds glTF 2.0 beside FBX:
- **Files:** a model asset (`kind mesh`) may be `.fbx`, `.gltf` (external or embedded buffers) or `.glb`, through `Assets/ModelFile.hpp`, which picks ufbx or cgltf by extension.
- **Axes:** glTF meshes arrive in the engine's axes (glTF +Y up and +Z forward become +Z up and +Y forward). *Since 2026-12-20 glTF keeps Blender's world, as FBX does: glTF (x, y, z) becomes (x, −z, y), so a model's front (+Z) faces −Y, its model front ([CoordinateSystem.md](CoordinateSystem.md#world-axes)). Before, glTF content stood half turned against Blender and FBX; the Materials and Sponza scenes turn their models half round to keep their views.*
- **Parts:** follow FD-23. A node with a mesh of several primitives becomes a group with one part per primitive (`<node path>/Primitive<n>`), so every part has one material.
- **Materials and images:** importing a glTF model (the development content scan, or `RavenSceneTool <Content> import-model <file>`) also writes each glTF material as `<stem>.materials/<n>.ravenmaterial`, and each embedded image as `<stem>.images/<n>.png|jpg` with a sidecar. Images beside the model keep their sidecars, or get one with the color space their use needs. `ReadModel` gives each glTF part its material (`ModelNode::Material`).
- **Stable IDs:** new parts, the generated materials and extracted images get IDs derived from the model's (`DeriveAssetId`), so every machine that imports the same file gets the same IDs. Parts recorded before keep theirs.
- **Not supported yet:** Draco and meshopt compression, data URIs in images, `KHR_texture_transform`, separate occlusion textures (only occlusion packed into the metallic-roughness texture is read), and sorted transparency (blended materials draw cut out at 0.5). *Since 2027-01-01 saving a `.gltf`'s external `.bin` reloads the model's meshes, skeleton and clips too.*
- **JPEG:** textures may be `.jpg` or `.jpeg` as well as `.png`; a stream is decoded only once it is complete (start and end markers), like PNG.

## LODs and merged parts (2026-12-25)

CR2 of [CrowdsDesign.md](CrowdsDesign.md#6-cr2-lods-built-2026-12-25) adds both to every model, FBX and glTF:
- **LODs:** LOD0 is the full mesh; loading it also makes up to four simpler versions, LOD1 to LOD4, and the GPU picks one per object and view. Nothing is stored beside the model, and nothing needs to be set. A mesh under 200 triangles gets none. What a LOD promises: [CrowdsDesign.md](CrowdsDesign.md#what-a-lod-is).
- **Merged parts:** parts that share a material can be drawn as one mesh, which is one draw instead of many. A model with one material: use the file's own ID. A glTF file with several: its sidecar lists `#material/<n>` for each material, and `#material/none` for parts without one. Use these where a model's parts never move apart, such as a unit in a crowd.
- **Existing glTF files need one re-import** to gain the `#material` parts: the development content scan does it, or `RavenSceneTool <Content> import-model <file>`. Until then, loading one reports that parts are missing. Existing part IDs stay as they are.

### Making your own LODs

Name a node like the full mesh's with `_LOD1` to `_LOD4` at the end; the full mesh may be named plainly or end in `_LOD0`. In FBX and glTF alike, `Body` with `Body_LOD1` and `Body_LOD2` is one part with two LODs, and the engine makes none for it.

- **Groups work too:** `House_LOD0` and `House_LOD1` may hold the same node names, and each node pairs with its namesake.
- **Lay them out as you like.** A LOD is drawn where the full mesh stands; its own node's place is ignored. It is no part of its own in the engine.
- **Give it the same materials** as the full mesh. In glTF, a surface whose material the full mesh lacks is left out with a warning.
- **A character's LOD needs the skin** its full mesh has.
- **Merged parts:** where some parts have a LOD and others lack it, the others use their next more detailed one.
- **Mistakes are reported at import:** a LOD without a full mesh, or past LOD4, stays an ordinary part, with a warning.

### LODs in separate files (2026-12-31)

A LOD may also be its own file beside the model, as other engines import one file per LOD ([CrowdsDesign.md, section 23](CrowdsDesign.md#23-lod-layers-1-and-2-2026-12-31)): `Knight_LOD1.fbx` and `Knight_LOD2.fbx` next to `Knight.fbx`.

- **Name it** like the model with `_LOD1` to `_LOD4` before the extension, in the model's format (`.gltf` and `.glb` count as one). The name before `_LOD` must match exactly, capitals included; `_LOD` itself may be written in any case.
- **Development finds it.** The content scan writes a `lod-file 1 "Knight_LOD1.fbx"` line into the model's `.ravenasset` and lists the file as no model of its own; a stray sidecar of a LOD file is reported for deletion. A packaged game gets the files with the model.
- **Each part takes its namesake** from every LOD file: a node by its name path, a merged material part by its material's name, so the files may number their materials differently. A part a LOD file lacks keeps its more detailed versions at that distance; it is not hidden.
- **A character's LOD file binds the same joints** by name; it may hold its own bind pose, at the cost of more joint matrices.
- **One kind per model:** a model with `_LOD` nodes inside cannot also have LOD files, and a LOD file has no LODs of its own. Either mistake stops the model from loading, with a message naming the file.
- **Saving a LOD file** reloads the model in a running scene. A `lods` line with sizes skips measuring, which makes these LODs load fastest.

### Choosing where LODs start

The engine places every LOD, its own and yours, where the difference is too small to see. To place them by hand, add one line to the model's `.ravenasset` file:

| Line | Meaning |
| --- | --- |
| `lods 0.5 0.25 0.1` | LOD1 starts where the mesh takes half the screen's height, LOD2 at a quarter, LOD3 at a tenth. LODs left out keep the engine's place |
| `lods off` | Always the full mesh |

The size is the mesh's longest side as a share of the screen's height, at high quality on a 1440-pixel-high screen; lower quality and smaller screens switch earlier. The line covers the whole model, and shadows and GI follow it. Save the file and a running scene shows the change. F7's *LODs* view, colours each object by the LOD in use.

### Made meshes are kept (2027-01-01)

A model's mesh, with its LODs, is made once on each machine and kept in the derived-data store ([CrowdsDesign.md, section 24](CrowdsDesign.md#24-lod-layer-3-the-derived-data-store-2027-01-01)). The next load of the same model reads it back instead: a Knight takes about 1 ms instead of 29.

- **Where:** `%LOCALAPPDATA%\RavenEngine\DerivedData` on Windows (the per-user data folder on macOS and Linux), shared by every game and checkout on the machine. Set `RAVEN_DERIVED_DATA` to an absolute folder to keep it elsewhere, for example on a larger drive.
- **Nothing to manage:** any change to the model, its LOD files or buffers, its `lods` line or the engine's importer makes a new entry. Entries no session has used for 30 days are removed; `RAVEN_DERIVED_DATA_DAYS` (1 to 3650) changes the age. There is no size limit.
- **Clearing it:** `RavenSceneTool clear-derived-data` removes the entries, any unfinished writes and the cleanup's marker, and nothing else in the folder; meshes are made again as they are used.
- **Packaged games:** `stage-player` puts each mesh's entry in the package's `Content/DerivedData`, so players never make LODs; it reuses this machine's entries, so packaging after a play session is quick.

## Skeletons and clips (2026-12-20)

Skeletal animation's A1 ([SkeletalAnimationDesign.md](SkeletalAnimationDesign.md#a1--import-2026-12-20-built-on-macos)) reads a model's skeleton, its skinned meshes and its clips, from FBX and glTF alike:

- **Sidecar.** A model with joints gets `skeleton <uuid>` and `clip "<name>" <uuid>` lines, with IDs derived from the model's, as parts' are. A vanished clip keeps its line and is reported.
- **Kinds.** `skeleton` and `animation` assets live inside their model file. An animation's project record names its clip: `animation <id> "<model>" clip "<name>"`.
- **Limits.** 256 joints, 4 weights a vertex, clips sampled at 30 Hz and at most 300 seconds long. Blend shapes and caches are skipped with a warning.
- **Test characters.** `SamplesTool create-walker-model` writes the walker character (`Meshes/Walker.fbx`, `Walker.gltf`). The KayKit Knight (CC0, `Meshes/KayKit`, recorded in its README) is a real rigged character in both formats.

## Animation graphs (2026-12-27)

An `.ravenanim` file ([AnimationGuide.md](AnimationGuide.md)) is an `animation-graph` asset: text with its ID in its header, as materials have. It names clips by ID; a scene that uses a graph holds its clips too, and a player's package takes the files they live in. An edit replaces it while the game runs, and a clip it newly names starts to load. Its events and its movement are lines of the graph, so the model files stay as their tool made them.

## Sky photographs (2026-11-30)

M8's V4 ([VisualQualityDesign.md](VisualQualityDesign.md#v4--sky-and-image-based-lighting-2026-11-30)) adds the `sky` asset kind: a Radiance HDR (`.hdr`) photograph of the whole sky, twice as wide as tall, with a sidecar like any file-backed asset (`kind sky`). A `LightingComponent` names one in `Sky`; the scene leases it like a texture.

- **Decoding** (`Images::DecodeSky`, stb_image with its HDR reader turned on in `Image.cpp`): linear RGB to half-precision RGBA, kept on the CPU as a shared `SkyImage`, which the renderer turns into its maps. While decoding, it measures the sky's mean luminance over the sphere with the sun capped at 64 times the median, and finds the brightest point, the photograph's sun.
- **Textures stay 8-bit:** a high-dynamic-range file named as a texture is rejected, since a sky is a different asset.
- **Reload:** editing the file reloads it like a texture (importer version `Sky`), and the renderer rebuilds the sky's maps.
- **Samples:** three Poly Haven skies (CC0) in `Games/Samples/Content/Skies`, recorded in its README.
