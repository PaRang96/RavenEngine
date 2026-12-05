# M6B design note: rendering and content

Status:
- **Decided (2026-11-26).** The five decisions that needed the owner (they change what designers or players see, or the scope) are settled; they are listed in [Decisions for the owner](#decisions-for-the-owner). The technical decisions are delegated and recorded in [Delegated decisions](#delegated-decisions), judged by business alignment and expandability.
- **Accepted (2026-11-28).** The owner accepted M6B as built in the joint review, including the delegated decisions recorded in B4–B8 ([exit check](#b8--exit-check-2026-11-28)). FD-27's every-object-moving budget, the one target left open, was met by its follow-up the same day ([record](#fd-27-follow-up--the-world-pass-and-the-sync-on-the-job-system-2026-11-28)).
- M6C (the previous stage) was accepted with M6A and the review amendments in the owner's joint review on 2026-11-27 ([GameServicesDesign.md](GameServicesDesign.md#m6c-exit-checklist-results-2026-11-25)).

This note settles FD-18 to FD-28 from [FutureDecisions.md, section 6](FutureDecisions.md#6-m6b--rendering-and-content) for M6B, the assessment's steps M6-9 and M6-10. Every "Today" statement was re-checked against the code at `0f593d6` on 2026-11-26.

---

## Reviewer guide

### Decisions for the owner

| # | ID | Question | Recommendation |
| --- | --- | --- | --- |
| 1 | [FD-18](#fd-18--material-model) | How designers author materials | **Decided 2026-11-26 (owner): (b).** A material **file** shared by many objects, referenced by ID; per-object tint stays; the file extension is `.ravenmaterial` (owner, 2026-11-27) |
| 2 | [FD-19](#fd-19--custom-material-shaders) | What a custom material shader may change | **Decided 2026-11-26 (owner), revised after research:** pixel shaders plus an engine-owned vertex offset hook with a declared maximum displacement; four textures and up to 16 named `float4` values declared per shader; compiled at build time for players and on a background compile queue in development |
| 3 | [FD-23](#fd-23--multi-object-fbx) | How a multi-part FBX keeps stable IDs when the modelling file changes | **Decided 2026-11-26 (owner), revised:** IDs generated once; imported files get a `.ravenasset` sidecar (ID, kind, import settings, part table), Raven's own formats carry their ID in their header, and the project file keeps only project settings; parts match by name path and renames are reported |
| 4 | [FD-26](#fd-26--lighting-in-v1) | How much lighting v1 has | **Decided 2026-11-26 (owner):** v1 keeps one sun plus ambient light; the renderer's target after v1 is physically based materials plus global illumination, and M6B must not block it |
| 5 | [The 2D run](#the-2d-run) | Whether to run Courtyard (2D) now | **Decided 2026-11-26 (owner): no 2D work at all for now, and Courtyard is removed.** Sprites stay as 3D world quads (the Samples Gallery), and B5 is checked against a Gallery baseline |

### Delegated decisions

| ID | Decision |
| --- | --- |
| [FD-20](#fd-20--sprites-and-transparent-objects) | Sprites join the render world. Cut-out sprites are GPU-culled like meshes; blended sprites keep exact back-to-front order through a CPU-sorted path fed from the render world. |
| [FD-21](#fd-21--textures) | Mip maps generated on the GPU at load, and a small fixed sampler set. Compressed texture formats wait for M7 cooking (a dependency, so an owner decision then). |
| [FD-22](#fd-22--asset-resolution) | Keep preloading at scene load; asset IDs written at runtime load on workers with a placeholder instead of stalling a frame. |
| [FD-24, FD-25, FD-27, FD-28](#other-decisions) | VMA for GPU memory (owner, 2026-11-26), no offscreen targets; measure 100% animated objects; threading already settled by M6C's job system. |

---

## Goals and fixed constraints

- **M6B exit (roadmap):** sprites and one custom material shader run on the GPU-driven path; a multi-object FBX imports with stable IDs. The 2D run was dropped with Courtyard (owner, 2026-11-26).
- **No regression:** the 50k animated steady state stays within measurement noise of M6C (same-day A/B), and the 3D captures stay within the M2 image tolerance.
- **Hot reload:** every new content type (material, shader, multi-object model) reloads with last-good recovery, like textures and meshes today.
- **No throwaway work**, **minimal tests**, **minimum spec** (the RTX 3070 Ti laptop, Release), and **third-party code never edited**, as in every stage.
- **Owner follow-up from M6A:** M6-9 rewrites the render-world sync and must find the 0.27 ms it gained at 50k animated objects ([DataModelDesign.md](DataModelDesign.md#m6a-exit-record-2026-11-24), item 4).

---

## FD-18 — Material model

### Today (checked)

- `MaterialComponent` holds three values inline on each entity: a base color, a base-color texture and a lit flag (`MaterialComponent.hpp:11-15`). `StaticMeshComponent` already has a per-object `Tint`.
- The render world turns each distinct value into a 32-byte table entry, found by a linear search and compared exactly. Entries are never removed while a scene lives (`RenderWorld.cpp:173-193`).
- The render world holds no texture leases; the scene does.
- `AssetKind::Material` and `MaterialAsset` already exist as names, but nothing loads them. `.ravensound` (M6C) is a precedent for a text-authored asset.

### Options

| Option | What designers see | Strength | Cost |
| --- | --- | --- | --- |
| (a) Values on each object (today) | Every object carries its own color and texture | No new file type | Changing "all red crates" means editing every crate; a custom shader would be repeated on every object; the table grows with every distinct value |
| **(b) A material file referenced by ID** | A `.ravenmaterial` text file (shader, colors, textures); objects point to it; per-object tint still works | One edit changes every object using it, live; the material ID is the table key and owns the texture leases | A new file type, edited as text until an editor exists |
| (c) Material file plus per-object overrides of any parameter | As (b), plus any value overridable per object | Most flexible | Every override combination is a new table entry again; animated overrides grow it every frame |

**Decision (owner, 2026-11-26): (b).** The change is additive: `MaterialComponent` gains the material `AssetRef`, and its inline values stay as defaults ([planning decision 7](../ROADMAP.md#planning-decisions-2026-11-24)).

**Recommendation: (b).** It keeps (a)'s per-object variation through the existing `Tint`, which covers the common "same material, different color" case without (c)'s table growth. Overrides beyond tint can be added later as their own decision without changing the file format. Existing scenes are rewritten by the sample generators (no hand migration).

---

## FD-19 — Custom material shaders

### Today (checked)

- Lit fragment shaders are written against `Raven/Material.hlsli`: fixed inputs (color, UV, normal, one sun light), one bindless texture array and one sampler.
- All GPU-culled meshes draw with one pipeline in one indirect call, one command per mesh. There is no per-material pipeline yet.
- Shaders compile at build time with DXC; players ship only compiled `.spv` files. In development, shader edits recompile live through DXC as an external tool.
- The owner already decided (2026-11-23, Q3) that per-material shaders arrive in M6 on the same command layout.

### Options

| Option | What designers see | Strength | Cost |
| --- | --- | --- | --- |
| **Pixel (fragment) shaders only** | Custom surfaces: patterns, scrolling, glow, dissolve, toon shading | Vertex layout, culling and the interface checks stay single; one pipeline per shader | No vertex movement in materials (wind on grass, wobble) |
| Vertex and pixel shaders | Also wind and wobble | Vertex effects | The GPU-culled path assumes one vertex transform; every vertex shader must be checked against the object layout, and culling bounds no longer hold when vertices move |
| **Fixed parameter record: 4 values + 4 textures, named in the material file** | Parameters by name (`EdgeColor`, `NoiseTexture`) | One material table with one stride for every shader | At most four values and four textures per material |
| Any number of typed parameters per shader | Unlimited parameters | Flexible | Variable sizes break the single table; reflection and validation per shader |
| Compile shaders at runtime in players | Mods could add shaders | — | Ships DXC (licensing and size), with no v1 need |

**Decision (owner, 2026-11-26), revised after a survey of Unreal 5 (Nanite World Position Offset), Unity 6 (SRP Batcher, GPU Resident Drawer), Godot 4, Bevy and id Tech:**

- **Vertex control:** the engine keeps its own vertex shader. A material may add an `Offset` function (the Nanite World Position Offset model) and must then declare its maximum displacement. Culling grows those objects' bounds by that amount, and only materials with an offset take their own, slower vertex path; plain materials keep today's path. Full custom vertex shaders stay excluded, as in every surveyed GPU-driven engine.
- **Parameters:** four textures, plus 0 to 16 `float4` values declared per shader as an HLSL struct and named in the material file. Material data lives in one GPU buffer, each material at its own offset, so a material pays only for the values it uses and the single table survives variable sizes. The names are checked against the compiled shader at load. Raising the cap changes one constant, not the format.
- **Compiling:** players ship only build-time shaders. In development a background compile queue (the process lane of AA2-HR-01) compiles them, and the last good version, or a placeholder for a new material, draws until each compile finishes.
- **Few shaders, rich data:** the survey shows that shader count, not parameter count, drives cost at scale (Nanite bins, Doom Eternal's few uber shaders), so variety comes from parameters and textures.
- The B0 contracts specify the fragment-side and vertex-hook plumbing before B2 (AA2-RND-01).

**Texture names and wrap (owner, 2026-11-27, after a survey of Unity, Unreal, Godot 4, Bevy and O3DE, all of which take parameter names from the shader or its material type):** the shader declares its texture names and whether each repeats or clamps, and the material file fills them by name, checked against the compiled shader like values. *Delegated shape:* one parameter struct per shader holds the named `float4` values and the named textures, each texture typed `RavenClampTexture` or `RavenRepeatTexture`; SPIR-V keeps the member and type names, so the engine reads both from the compiled shader, and the shader samples with `RavenSample(parameters.Noise, uv)`, the wrap fixed by the type. Fixed slot names and numbered slots were the alternatives; no surveyed engine uses them.

**Original draft recommendation, kept for the record:** pixel shaders only, a fixed record of four `float4` values and four texture indices, names mapped to slots in the material file, compiled at build time and reloaded live in development. Naming in the file gives the readability of typed parameters without breaking the single table. Vertex effects stay possible later as a separate decision; they would not change the parameter record or the files.

---

## FD-20 — Sprites and transparent objects

*Delegated.*

### Today (checked)

- Sprites are gathered on the CPU every frame, culled on the CPU, sorted (layer, order, depth, submission) and drawn in instanced runs, each run binding its own per-texture descriptor set. They never enter the render world.
- The M6C UI overlay already draws instanced quads from the bindless texture array with the shared sampler, and was built for sprites to share ("feed 2" in [UIDesign.md](UIDesign.md)).
- Courtyard draws only sprites. It is removed (owner, 2026-11-26); the Samples Gallery's opaque and blended quads remain the sprite content.

### Decision

- Sprites join the render world and the bindless array, using the overlay's instance format (corrected by [B0 contract 4](#4-sprites-aa2-rnd-03-q8-and-q9): they use the render world's object record and share only the sampling header). The per-texture descriptor sets and per-texture samplers go away.
- **Opaque and cut-out sprites** are GPU-culled like meshes and ordered by real depth; Opaque draws exactly as today, and `Cutout` is a new mode that discards transparent texels (Q9, delegated; corrected 2026-11-27 by [B0 contract 4](#4-sprites-aa2-rnd-03-q8-and-q9), since mapping sort layers to depth would have changed what is on screen).
- **Blended sprites and blended meshes** keep exact back-to-front order: the visible ones are sorted on the CPU from render-world data, as today, so nothing changes on screen. Sort layer and order apply only to them.
- A GPU sort or order-independent blending only if a measured blended count needs it.

**Why:** both behaviors players see today (hard and soft edges, exact order) stay, the common case becomes GPU-driven, and the overlay work is reused, not replaced.

---

## FD-21 — Textures

*Delegated.*

### Today (checked)

Every texture is RGBA8 with one mip level. The bindless set has one clamp sampler without mip filtering, and each texture also creates its own identical sampler.

### Decision

- **Now:** generate mip maps on the GPU at load, and a fixed sampler set (clamp or repeat × linear with mips), chosen per material texture. This removes the shimmer of distant textures, which shows most in the 50k-object scenes, with no new dependency and instant reload. Cost: about a third more texture memory.
- **At M7:** cook block-compressed textures for players. That needs an encoder library, so it comes to the owner as a dependency decision then.

---

## FD-22 — Asset resolution

*Delegated.*

### Today (checked)

- Scene load already preloads every asset referenced by any component field (`LeaseAssets`, through the field table), so authored content never loads mid-frame.
- An asset ID written by game code at runtime that no component referenced at load still loads synchronously on first use: inside the render-world sync, in sprite gathering, in the UI and in audio. *(Done in B6, 2026-11-28: these load in the background with placeholders.)*
- No first load uses a worker. Leases live as long as the scene.

### Decision

- Keep the preload (it already covers assets that game rules components reference).
- **Runtime-only IDs load on the job system** with placeholders: a white texture, an untextured material, a silent sound. A mesh that is not ready is not drawn or picked until it is (no wrong bounds). The GPU upload moves into one per-frame upload batch (M6-10).
- Leases stay scene-lifetime; release while a scene lives waits for a measured memory need.

**Why:** players never see a frame stall; a brief placeholder appears only for content no scene referenced, which games can avoid by referencing it from a component.

---

## FD-23 — Multi-object FBX

### Today (checked)

The FBX importer rejects files with more than one mesh node. One project record maps one asset ID to one file. *(Done in B7, 2026-11-28: part tables in sidecars.)* Unknown project records are skipped with a warning, which leaves room for sub-asset records.

### Options

| Option | What designers see | Strength | Cost |
| --- | --- | --- | --- |
| **(a) IDs generated once and stored as records in the project file** | Re-importing after edits keeps every reference; a renamed part is reported and can be repaired in one line | References survive renames and re-exports | The project file grows one record per part; an import command writes them |
| (b) IDs computed from each part's name/path in the file | Nothing stored | No records | Renaming a part in the modelling tool silently breaks every reference to it, with nowhere to fix it |
| (c) Merge all parts into one mesh | One mesh per file | Simplest | Loses per-part transforms, picking and materials |

**Decision (owner, 2026-11-26): (a), with the storage revised so that asset properties and project settings are separate** (the Godot model, compared with Unity's `.meta` files):

- **Imported files** (PNG, FBX, WAV and the other decoded formats) get a sidecar beside them, for example `Cube.fbx.ravenasset`. It holds the asset ID, its kind, its import settings (color space now; mips and compression later) and, for models, the part table: each part's name path and ID.
- **Raven's own formats** (`.ravenscene`, `.ravensound`, `.ravenmaterial`) store their ID in their own header, so they need no second file.
- **`Project.ravenproject` keeps only project settings:** the scene order and startup scene, the window title and the physics layer names.
- **Discovery:** development scans `Content/` at startup, and the reload service's existing watch reimports new or edited sidecars live. Packaging writes one generated index, so players never scan.
- **Reported, never silent:** a source file without a sidecar gets a new ID with one log line; a sidecar without its source is reported as an orphan; two files with one ID (a copy) are reported and the copy gets a new ID.
- **Timing:** the split lands at the start of B2, before `.ravenmaterial` exists, as `raven-project 3` with a converter from today's records; the sample generators regenerate their content.

**Original draft recommendation, kept for the record: (a), with (b)'s convenience.** A `RavenSceneTool import-model` command (and the live reload) matches parts by name path first, so ordinary re-exports need nothing. New parts get new IDs, and a part whose name vanished is reported with its old ID so a rename can be repaired. Each part becomes a mesh sub-asset; the file's node hierarchy is instantiated as entities.

---

## FD-26 — Lighting in v1

### Today (checked)

One directional light plus ambient, simple diffuse shading, no shadows. The v1 goal names scale, not visual features. The Arena sample looks flat: objects do not appear grounded.

### Options

| Option | What players see | Strength | Cost |
| --- | --- | --- | --- |
| **(a) Keep today's lighting for v1** | Flat look | No renderer work beyond the roadmap | The samples look plain |
| (b) Directional shadows | Objects grounded; the largest visual gain for one feature | Biggest improvement per effort | Needs an offscreen pass (FD-25) and culling for a second view; adds to M6B |
| (c) Many point and spot lights | Richer scenes | — | A light-culling structure; changes every lit material |
| (d) Physically based materials | Standard asset-store look | — | More textures per material; changes FD-18, FD-19 and FD-21 together |

**Decision (owner, 2026-11-26): (a) for v1; the target direction after v1 is (d), physically based materials, plus global illumination.** M6B keeps that path open without building any of it (no throwaway):

- FD-19's four textures fit the usual PBR set: base color, normal, packed occlusion/roughness/metallic, emissive. Its up to 16 values cover the PBR factors.
- Normal maps need vertex tangents, which `ColorVertex` lacks today. The B7 FBX importer keeps the tangent data reachable, and tangents join the vertex layout when PBR lands, not before.
- Directional shadows remain the first step, because GI builds on them. GI and PBR also need an HDR offscreen target with tone mapping, which FD-25's per-view split keeps possible.
- `Material.hlsli` keeps lighting behind its one lighting function, so PBR and GI replace that function rather than every material shader.

**Original draft recommendation: (a) for v1, (b) as the first renderer item after v1.** M6B's material and shader work keeps (b) open: shadows would add one input to `Material.hlsli` and one pass, without changing material files.

---

## The 2D run

The project rule is that 2D runtime testing needs an explicit owner request. Courtyard builds, but its movement has not been run through the renderer rewrites since M1, and M6B moves its sprites to a new path.

**Decision (owner, 2026-11-26): no 2D work at all for now.** "We can make things in 2D, but no value for now." The Courtyard sample is removed with the review amendments, together with the 2D-only `Collision2D` helpers that only Courtyard calls. The engine keeps sprites as 3D world quads, the overlay and the UI. B1 becomes a sprite baseline: the Samples Gallery's opaque and blended quads captured on today's path, so B5 is compared against it.

**Original draft recommendation:** request it now as step B1. It records Courtyard's look and play on today's path, so the sprite move (B5) is compared against a known-good baseline, and the exit's "owner-requested 2D run" is checked against the same captures.

---

## Other decisions

*Delegated; each keeps its trigger from FutureDecisions.md.*

| ID | Decision |
| --- | --- |
| FD-24 GPU memory | *Owner decision, 2026-11-26 ([planning decision 16](../ROADMAP.md#planning-decisions-2026-11-24)), replacing the delegated draft:* textures, staging buffers and attachments are sub-allocated through AMD's Vulkan Memory Allocator (VMA, MIT), vendored unmodified behind a Raven seam when B3 or B6 starts. It removes the per-resource allocation cap and load hitches and provides the memory budget. M6B still records the texture count and the device limits. |
| FD-25 Offscreen targets | Stay swapchain-only unless FD-26 changes. When `VulkanGpuScene` is touched, per-world state is separated from per-view state so a second view needs no rewrite. |
| FD-27 Every object moving | Measured in M6B (100% of 50k animated) after the render-world sync rewrite; if it misses, tighten the single-threaded path, then use the job system. *Missed in B2 and B8 (8.7–9.0 ms p95); met by the follow-up on 2026-11-28 (2.74–2.88 ms p95): the world pass and the sync run on the job system ([record](#fd-27-follow-up--the-world-pass-and-the-sync-on-the-job-system-2026-11-28)).* |
| FD-28 Threading | Settled by M6C's shared job system: host stages may use it; game systems stay single-threaded. |

---

## B0 contracts (2026-11-27)

The renderer and content contracts M6B builds against, written before any B2 code (AA2-DOC-07). Each names the assessment finding it settles; the assessment holds the evidence. All are delegated technical decisions within the owner's FD-18, FD-19, FD-23 and Q8/Q9 answers.

### 1. Fragment ABI v2 and the material record (AA2-RND-01, FD-19)

- **The lit fragment input grows additively** (`Raven/Material.hlsli`): `nointerpolation uint Material` and `float3 WorldPosition` join locations 0-6. Shaders that declare a subset keep compiling, because the interface checker accepts subsets. Accessors hide the layout: `RavenMaterialValue(i)`, `RavenMaterialTexture(i, uv)`, and a `RavenFrame` struct (time, delta, camera position). No shadow slot is reserved: shadow coordinates come later from `WorldPosition` and the frame uniform.
- **The material record (`GpuMaterialData`)** becomes BaseColor, four texture indices, four sampler indices, flags, and an offset to the material's values. Values live after the fixed record in the same buffer, 0 to 16 `float4` per material as its shader declares (FD-19's variable-size table), so a material pays only for the values it uses. The sampler slots name the single clamp sampler until B3's sampler set. The widening lands before B2's material table; the static asserts, `GetBufferLayouts` and `GpuScene.hlsli` change in the same snippet.
- **The frame uniform gains `Time`**, and its set and the materials binding become fragment-visible. The fragment checker accepts the new read-only bindings and locations. Color, Unlit, Normals and Wireframe move to the accessors at the start of B4.
- **Versioning:** the ABI is recorded as v2 in [GpuDrivenDesign.md](GpuDrivenDesign.md) G4. It is engine-private until B4 lets games author shaders; from then on it is part of the game contract.
- **Checked by** one capture comparison at the M2 tolerance after the port.

### 2. The vertex offset hook (FD-19)

- The engine keeps its vertex shader. A material shader may define `float3 RavenOffset(RavenOffsetInput input)`, called after the object transform, in world space, with the same inputs as the fragment side plus the vertex position and normal.
- **A shader with an offset must declare `RAVEN_MAX_OFFSET` (metres).** The material loader rejects a shader that defines the function without the bound. Culling grows each such object's bounding sphere by the bound, so an offset can never pop an object out of view.
- **Two vertex programs:** materials without an offset keep today's vertex path and pipeline; materials with one get a vertex program compiled with the hook. Grouping (contract 3) keys on the pipeline, so plain materials pay nothing.
- Normals are not re-derived from the offset in v1; a shader that needs them returns its own from an optional `RavenOffsetNormal`.

### 3. Draw grouping, retirement and commands (AA2-RND-02)

- **Group key:** (pipeline key, mesh), where the pipeline key is (material shader, blend class, cull mode, offset or not). The default cull mode stays none (double-sided), as today. Groups live in a hash map, and the group is recomputed when the material or the mesh changes.
- **Tint-only changes take the cheap path:** a per-slot record of the mesh reference means a `Tint` write never re-resolves the mesh. `Tint` stays on `StaticMeshComponent`, because moving it would lose authored values.
- **Retirement:** a group whose count reaches zero goes to a free list, and its slot draws an empty command, so group IDs stay stable.
- **Commands:** each mesh record stores its `CommandIndex`. The plan lays commands out contiguously per pipeline, Cull writes `Commands[mesh.CommandIndex]`, and the frame issues one indirect draw per pipeline range. Debug views draw all ranges with one engine pipeline.
- **The mesh table is a persistent device buffer,** uploaded only when a group is added or retired or a mesh's revision changes. Mesh hot reload bumps a revision counter (today it relies on the per-frame re-resolve). The command templates are still reset on the GPU every frame, because Cull accumulates instance counts.
- **Skinning stays out of v1:** the 128-byte object record does not widen. A later per-object vertex-base override would go in a parallel stream.
- **Order in M6B:** this restructuring is the first render-world work, before B2's material keying, because B2 keys entries on the same group code.

### 4. Sprites (AA2-RND-03, Q8 and Q9)

This corrects the FD-20 draft, which would have changed what players see:
- **Opaque sprites stay exactly as today:** real depth, depth-written, no alpha test, sort fields ignored.
- **`Cutout`** is appended to `SpriteBlendMode` (stored ordinals stay valid). It is depth-ordered like Opaque and discards below alpha 0.5.
- **Opaque and Cutout sprites become render-world objects:** one shared quad mesh group, a material per texture and blend class, and the normal cull and indirect path.
- **Blended sprites keep their exact back-to-front CPU sort,** now fed from render-world data and drawn with a blend pipeline. Sort layer and order apply only to them.
- **Sprite sheets (Q8):** `SpriteComponent` gains `Vec4 UvRect` (default 0, 0, 1, 1) and `Vec4 SizePivot` (default size 1, 1, pivot 0.5, 0.5), multiplied with the world transform, so existing sprites look the same. Per-sprite UV and pivot travel in a parallel `SpriteData` stream indexed by slot, so mesh records stay 128 bytes. Its upload is measured at 50k. *(B5, delegated: the pivot went into the world rows and the UV rectangle into the unlit sprite's first normal row, so no stream was needed; see the [B5 record](#b5--sprites-on-the-gpu-path-2026-11-27).)*
- The overlay's screen-space quad format is not culled on the GPU. Sprites share only fragment helpers with it, through an `.hlsli`. The comments in `Overlay.hpp` and `UIDesign.md` that promise a shared instance format are corrected when B5 lands.

### 5. Uploads and descriptors (AA2-RND-04)

Recorded in full in [RendererDesign.md](RendererDesign.md) when the batch lands:
- **One per-frame upload batch** is the first texture change in M6B, before mips: one command buffer per frame that signals the timeline semaphore and ends in a transfer-to-fragment barrier. Textures created cleared use `vkCmdClearColorImage` instead of a CPU zero buffer (the 4 MB per glyph page goes). The bindless element is handed out at once, which is safe because the batch is submitted on the same queue before the frame that first samples it.
- **B3's mip chain** records into the batch's command buffer, after a format-feature check.
- **Development texture reload** keeps rewriting the element in place. Once the per-upload fence wait is gone, it first waits for the timeline: a rare one-frame stall in development only.
- **Placeholders and streaming (B6)** never rewrite in place. They take a new element, material and sprite entries switch through one per-asset content-revision event, and the old element is retired through the timeline. This needs contract 6's keyed material map, so it follows B2.

### 6. The material table (AA2-RND-05, FD-18)

- **Keyed by material asset ID,** plus one default entry per distinct inline value of `MaterialComponent` (the additive B2 change). Entries own their texture leases and carry dirty flags and a free list, so a material edit uploads only its entry, through Scatter with the record stride as a parameter.
- **A freed bindless element is reset to white** before it is reused, so a stale index never samples another texture.
- **Non-finite values never enter the table:** the render world hides an object whose Tint or inline values are NaN or infinite, logging once per entity; the `.ravenmaterial` parser rejects non-finite values and unknown parameters and keeps the last good version.

### 7. Material shaders as content (AA2-RND-06, AA2-HR-01)

- **`AssetKind::Shader`** is an asset kind (one row in `AssetKinds.hpp`). A game's shaders are compiled by a build rule beside `raven_add_game` into staged `.spv`; players ship SPIR-V only, never DXC.
- **In development** each shader is watched through the reload service and compiled on its process lane, with last good recovery.
- **One pipeline per (shader, render state)** is built off the main thread and published and retired on its own; one shader's edit never rebuilds the others. Debug views keep the engine's pipeline bundle.
- **A missing or failed material shader** draws with the engine's lit pipeline, with one warning.
- **Pipeline cache:** startup pipeline creation is measured with four shaders; a `VkPipelineCache` in the user-data folder comes only if the numbers ask for it.

### 8. Device limits and bindless classes (AA2-RND-07)

- Device selection reads the Vulkan 1.2 descriptor-indexing limits and rejects a device below the 4,096-texture bindless capacity with a named reason. MoltenVK's portability-subset features are queried and logged once.
- **Allocation classes** in the bindless array: element 0 white; an engine reserve (64 elements, for glyph pages and engine textures); content for the rest. A full content class returns the placeholder with one log line instead of throwing, so content can never starve the UI.
- Per-class counts are reported in the resource stats and the B8 measurements.

### 9. Asset sidecars and `raven-project 3` (FD-23)

- **Sidecar** `<file>.ravenasset` beside every imported file, a small text file:
  ```
  raven-asset 1
  id 4f6c2c8e-6c7e-4a51-9a0d-0f8a0b6b2a10
  kind texture
  color-space srgb
  ```
  Models add one `part <name path> <id>` line per part (B7). Unknown keys are skipped with a warning, like project records.
- **Raven's own formats** (`.ravenscene`, `.ravensound`, `.ravenmaterial`) carry their ID in their header, so they have no sidecar.
- **`Project.ravenproject` (`raven-project 3`)** keeps only project settings: scene order and startup scene, window title, fixed-step rate, physics limits and layer names. Asset records leave it.
- **Discovery and reports:** development scans `Content/` at startup, and the reload service's watch picks up new or edited sidecars live. A source without a sidecar gets a new ID, with one log line, and the sidecar is written. A sidecar without its source is reported as an orphan. Two files with one ID (a copied file) are reported, and the copy gets a new ID. Packaging writes one generated index, so players never scan.
- **Conversion:** `RavenSceneTool upgrade-project` turns a `raven-project 2` file into version 3 plus sidecars, keeping every ID, so scene references survive. The sample generators then write version 3 directly.

### Contract changes (one window, at the start of B2)

Everything that changes the game contract lands in one commit series at the start of B2, so games rebuild once (rule 10 of [CodingRules.md](CodingRules.md)). The rest of M6B is private code.

| Change | Kind | Source |
| --- | --- | --- |
| `MaterialComponent` gains `AssetRef<MaterialAsset> Material`; inline fields stay as the default entry | Layout, persisted, additive | FD-18 |
| `SpriteComponent` gains `UvRect` and `SizePivot`; `SpriteBlendMode` gains `Cutout` | Layout, persisted, additive | Q8, Q9 |
| UI `Style` gains a font (`AssetRef<FontAsset>`) and weight; `UiText { Key, Args }` beside the string overloads | Layout, not persisted | AA2-MEDIA-05, MEDIA-06 (FD-31) |
| `ComponentInfo` gains the host-owned flag, replacing the hard-coded list | Layout, not persisted | AA2-ECS-02 steps 1-2 |
| `FieldKind` ordinals pinned with explicit values | Hash only | AA2-ECS-01 |
| Dead public APIs deleted | Hash only | AA2-CORE-04 |
| `/utf-8` for engine targets; hidden visibility for game modules | Hash only (build inputs) | AA2-BLD-04, HR-02 step 1 |

Left for the contract window of the work that builds them, since M6B does not need them: `GameServices::HasUserData` (AA2-GP-05 step 2), per-bus audio pause (MEDIA-07), the picking hit point and source (GP-08), 2D and analog input (GP-10), and moving host headers off the game include path (CORE-03). Each costs one more game rebuild then, which is cheaper than reserving fields for features not yet designed.

FD-16 covers saved data: added fields take defaults that reproduce today's output, nothing is removed or retyped, and quick-saves are memory-only.

### Tracked tests (minimal-tests rule)

One new case only: `SceneFileTests` loads a scene saved before B2 and checks that `MaterialComponent`'s inline values survive the additive change. Everything else in M6B is checked through captures and measurements, as M2 and M3 were.

### Threads and processes

| Work | Where |
| --- | --- |
| Render-world sync, material table upkeep, upload batch recording | Main thread, inside Extract and Render; since the FD-27 follow-up, objects that only moved are placed on the job system and every other write stays on the main thread |
| World pass (`Scene::UpdateWorldTransforms`) | The job system for depths of more than 1,024 entities since the FD-27 follow-up; structural changes and logging on the main thread |
| Texture decode and mip CPU work for runtime-only IDs (B6) | Job system, background priority |
| Shader compiles | The reload service's process lane: one DXC process per compile |
| Pipeline creation for a changed shader | A worker, published on the main thread between frames |
| Sidecar scan at startup | Main thread once; the reload service afterwards |

### macOS and Linux (M4)

Each contract stays within Vulkan 1.2 with descriptor indexing, which MoltenVK provides. Contract 8 makes a device below the limits fail with a reason instead of later. GPU mip generation needs `VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT` on RGBA8, which the format check covers. Nothing in M6B adds platform code outside the platform layer.

### Sprite budget, set before B5

From M6C measurement 7 (the UI overlay, 0.12-0.17 ms p95 per frame) and the 50k mesh path: 10k sprites, cut-out and blended mixed, must cost at most 1.0 ms of CPU and 1.0 ms of GPU per frame on the laptop in Release. B1 records today's path against the same scene, and B5 must beat it.

## Step order

Each step leaves nothing to replace. Steps that need an owner decision start after it.

*Revised 2026-11-27 with the B0 contracts:* the render-world grouping moves ahead of material keying, and the upload batch ahead of mips, because each later step builds on the earlier code (AA2-RND-02, RND-04).

| Step | Content | Uses |
| --- | --- | --- |
| B1 | **Sprite baseline:** the Samples Gallery's opaque and blended quads captured on today's path (replaces the 2D run, owner 2026-11-26), plus the 10k-sprite baseline for the budget | The 2D run decision |
| B2 | **Contract window and materials:** the contract changes above; `raven-project 3` with sidecars (contract 9); device limits and bindless classes (contract 8); the render-world grouping restructure (contract 3, including the 0.27 ms sync cost); then `.ravenmaterial`, `MaterialComponent` referencing it, and the keyed material table owning its texture leases (contract 6), with hot reload; samples regenerated | FD-18, FD-23 |
| B3 | **Textures:** the per-frame upload batch first (contract 5), then GPU mip generation into it, the sampler set, and per-texture samplers removed. VMA is vendored here, after the owner approves the download | FD-21, FD-24 |
| B4 | **Material shaders:** fragment ABI v2 and the vertex offset hook (contracts 1-2), shader assets with their build rule and per-shader pipelines (contract 7), one indirect draw per pipeline range, live reload | FD-19 |
| B5 | **Sprites on the GPU path:** sprites in the render world on the overlay instance format, cut-out GPU-culled, blended CPU-sorted from the render world | FD-20 |
| B6 | **Asset resolution:** runtime-only IDs on the job system with placeholders; the per-frame upload batch | FD-22 |
| B7 | **Multi-object FBX:** sub-asset records, `import-model`, rename reporting, hierarchy instantiation | FD-23 |
| B8 | **Exit check** with every measurement | All |

## Implementation record

### B1 — Sprite baseline (2026-11-27)

- **Images:** `scripts/Compare-Captures.py capture out/captures/m6b-b1-reference` (Release) recorded the first frames of Perspective, Gallery, Assemblies, Puzzle, Collection and Benchmark-500 on today's path. Every later step compares against these at the M2 tolerance; the Gallery's two opaque and two blended quads are the sprite reference. The folder is ignored evidence and is recaptured only from this commit's code.
- **Sprite scene:** `SamplesTool create-sprite-benchmark <output> 10000|0` builds a 100 x 100 wall of quads facing the camera, opaque and blended in a checkerboard with both sample textures, and a control scene with the same camera and light but no wall. `scripts/Benchmark-Windows3D.py sprites <label>` generates both into a snapshot, measures each three times alternately for 4 s at 1280 x 720, and reports the loaded scene minus the control. The frame trace gained a `sprites` column (sprites submitted per frame).
- **Today's cost of 10k sprites** (laptop, Release, 60 Hz FIFO, medians of three runs):

  | | p50 | p95 |
  | --- | --- | --- |
  | CPU preparation | 2.62 ms | 2.87 ms |
  | of which renderer prepare (cull, sort, batching) | 1.73 ms | 1.92 ms |
  | of which record and submit | 0.47 ms | 0.52 ms |
  | of which sprite gathering | 0.04 ms | 0.06 ms |
  | GPU | 0.45 ms | 0.89 ms |

  The wall draws in 2,648 instanced runs, because alternating textures and blend modes break runs. B5's budget (1.0 ms CPU and 1.0 ms GPU for the same scene) needs the CPU cost to fall by more than half; the GPU cost is already within it.

### B2, part 1 — the contract window (2026-11-27)

The game-contract changes of the window above, landed together:
- **Format pins:** `FieldKind` and every stored component enum carry explicit values, and `SceneFile.cpp` asserts its kind table follows them; FD-10 gained its version policy.
- **The host-owned flag:** `ComponentIsHostOwned` comes from `HostOwned<T>` in each `ComponentInfo`, replacing the hard-coded list type-erased callers used.
- **Build inputs:** every project target compiles with `/utf-8`; game modules build with hidden visibility and no longer refuse a non-Windows configure.
- **Additive fields:** `SpriteComponent::UvRect` and `SizePivot` (today's CPU path honours the size and pivot; `UvRect` and `Cutout`'s discard come with B5's GPU path, and `Cutout` draws like Opaque until then); `SpriteBlendMode::Cutout`; `MaterialComponent::Material`; `Ui::Style::Font` and `Weight`; `UiText` with `Ui::Localize`, which shows the key with its arguments until string tables exist; `AssetKind::Font` and `FontAsset`.
- **Removed:** `AssetResources`, the `PngFileWatch` class, the six `VulkanContext` entry points only it used and the camera-only `DrawFrame` overloads; `AudioPlayer` lost its uncached path and its catalog, and moved to `Private/Audio`.
- **Checked:** Debug and Release build; the 9 tests pass; all six captures are bit-identical to B1's; the Arena determinism check passes, its 600-tick hash now `36f045813e737e08` because the new fields are part of every captured scene.

### B2, part 2 — asset identity with the files (2026-11-27)

Contract 9, built:
- **Formats:** `.ravenasset` sidecars (`Private/Assets/ContentIndex.*`); scene files gained an asset section written first, which older readers keep as an unknown section, and `ReadSceneFileId` reads it from the first 64 bytes; `raven-sound 2` adds `id`. `raven-project 3` holds settings and the scene order; `content index` with `asset` records is a packaged player's generated index. Version 2 projects and version 1 sound events are still read.
- **Discovery:** a version 3 project scans its content root; development writes the sidecars of new imported files. The project watch now reads the project text plus a fingerprint of every asset file, so a new or edited sidecar republishes the project on the reload service's audit, with no watch per file.
- **Tools:** `RavenSceneTool upgrade-project` and `list`; `stage-player` writes the generated index, and now also the project's `fixed-step` and `physics-limits`, which the version 2 manifest had dropped. `SamplesTool` and `ArenaTool` write the IDs into what they generate (scene headers, sound events, clip sidecars); the benchmark and capture scripts read scene IDs through `list`.
- **Content:** both game roots were upgraded; their `list` output is identical before and after, and regenerating Arena's sounds reproduces the upgraded files byte for byte.
- **Checked live:** a PNG dropped into Samples' content during a session got its sidecar and the project republished in about two seconds. A copied PNG with its copied sidecar, sorting before the original, got the new ID while the original kept its own; a first version of the rule gave the new ID by path order and so broke the original's references. That bug was found by this check and fixed before commit, and the engine kept the last good world meanwhile. Copies with equal timestamps rewrite nothing and are reported.
- **Also checked:** the 9 tests; the Arena determinism hash is unchanged (`36f045813e737e08`); Arena's staged player project decodes; all six captures are bit-identical to B1's.

### B2, part 3 — device limits and bindless classes (2026-11-27)

Contract 8, built:
- **Selection:** device selection reads `VkPhysicalDeviceVulkan12Properties` and rejects a device whose update-after-bind sampled-image limits (per set or per stage) are below `BindlessTextureCapacity` (4,096), naming the limit in the "No Vulkan GPU meets" message beside the missing features.
- **Classes** (`VulkanTextureDescriptors`): element 0 is the context's white texture; elements 1–64 are the engine reserve; content takes 65–4095. `CreateManagedTexture` takes a `TextureUse` (Content by default); the text system's glyph pages use Engine, and textures the context creates itself are engine textures. A full class gives the texture element 0 and logs one warning per fill instead of throwing; replacing such a texture never overwrites white.
- **Release:** a freed element is pointed at white before it returns to its class's free list (AA2-RND-05 step 1), so a stale index shows white, never another texture.
- **Stats:** `VulkanResourceStats::BindlessEngine` and `BindlessContent`.
- **Checked:** a temporary probe (deleted) filled both classes, 4,100 content and 70 engine textures: 4,031 and 64 elements were used, each class logged once, and releasing everything returned both counts to zero, with freed elements reused. The 9 tests pass, and the six captures are bit-identical to B1's.
- **Found by the probe:** every texture still creates its own `VkSampler`, and the test laptop's driver allows 4,000 samplers, so content cannot actually reach the class limit before validation errors. B3 already removes per-texture samplers for the fixed sampler set, which removes this limit too; until then the practical texture limit is about 4,000.
- **Left to the macOS port:** logging MoltenVK's portability-subset features. Their structure exists only in Vulkan's beta header, which the build does not enable, and no Windows device reports the extension, so it cannot be built or exercised here. It is listed in [PlatformHandoff.md](PlatformHandoff.md).

### B2, part 4 — draw groups, the command index and the 0.27 ms (2026-11-27)

**Measurements 3 and 2, taken first.** `SamplesTool create-benchmark` takes a placement (`scattered`, the default and the realistic baseline; `contiguous`, the same animated fifth first in the scene file through sequential entity IDs; `all`), and `Benchmark-Windows3D.py scale --animation` passes it on. One same-day run on the test laptop, 50k objects, auto FIFO at 165 Hz, three runs each, before the restructure:

| Placement | Render-world sync p50 / p95 | World pass p50 / p95 | CPU preparation p50 / p95 | FPS |
| --- | --- | --- | --- | --- |
| Scattered fifth | 0.89–0.94 / 1.07–1.21 ms | 1.38–1.45 / 1.56–1.72 ms | 2.79–2.95 / 3.16–3.56 ms | 165.0 |
| Contiguous fifth | 0.60–0.61 / 0.71 ms | 1.13–1.17 / 1.38–1.39 ms | 2.12–2.17 / 2.48–2.51 ms | 165.0 |
| Every object | 2.32–2.35 / 2.59–2.65 ms | 4.19–4.25 / 4.56–4.76 ms | 7.95–8.02 / 8.57–9.04 ms | 121.7–123.3 |

- **The 0.27 ms is explained: change locality** (AA2-PERF-07). With the animated fifth contiguous in the file, the sync returns to the pre-M6 0.63–0.69 ms and the world pass to the pre-M6 1.07–1.19 ms; scattered reproduces M6A's 0.90–0.93 ms. M6A's random 64-bit IDs order scene rows randomly, so the changed objects are spread through the pools and every write misses cache. The code is not slower. Scene files are not reordered to hide it; scattered stays the baseline.
- **FD-27 misses:** with every object moving, CPU preparation is 8.6–9.0 ms p95 against the 3.5 ms budget, mostly the world pass (4.2 ms) and the sync (2.3 ms). FD-27's rule applies: tighten the single-threaded path first, then use the job system. The scattered p95 of 3.16–3.56 ms is also at the edge of the 3.5 ms budget. Both are taken up after B2's material table and measured again at B8.

**Contract 3, built:**
- **Groups** (`RenderWorldState.hpp`): `DrawGroup` keyed by `DrawGroupKey` (`DrawPipelineKey` of shader, blend, cull and offset, plus the mesh handle) in a hash map; `MeshHandle` gained a `std::hash`. Every lit object uses the default pipeline key until B4. A group whose count reaches zero is retired: it leaves the map and goes to a free list, and the next new key reuses its ID.
- **Tint-only writes:** each slot keeps the mesh reference it resolved, so a `StaticMeshComponent` write that keeps `Mesh` reuses the group's handle and never calls the resolver.
- **Revisions:** the world bumps `LayoutRevision` when a group is added, retired or reused and `CountRevision` when any count changes. The context bumps a mesh revision when managed mesh contents are swapped or released.
- **GPU** (`VulkanGpuScene`): the mesh table is a resident device buffer, resolved and uploaded only when the layout or mesh revision changes; before, every group was resolved every frame. Live groups get commands sorted by pipeline key, each table entry stores its `CommandIndex` (the former padding word), and Cull writes `Commands[mesh.CommandIndex]`. Templates live in their own buffer, uploaded when counts change and copied over the commands on the GPU every frame, because Cull accumulates instance counts. The frame issues one indirect draw per pipeline range; debug views draw every range with their one pipeline.
- **Checked:** a temporary CPU probe (deleted) showed a tint-only write resolving nothing and changing no revision, a new mesh reference resolving once, and removing every object retiring the group, which the next object reused. The 9 tests pass and the six captures are bit-identical to B1's. In Debug, with Samples running, replacing `Cube.fbx` with the sphere redrew every cube user (the boxes and the floor slab) through the resident mesh table, and restoring it brought the cubes back; the shader reload steps of the live check pass. The tracked live check (`scripts/Test-Windows3DLive.py`) does not run to its end: its screenshot comparisons predate M6C's on-screen problem overlay, and one awaited message changed in the review amendments. It found one real regression from part 2: a broken scene file made the project retry its import several times a second, each retry rescanning the content and repeating its warning. Both were reported for the owner's approval. *Fixed (owner, 2026-11-27, option A):* the project watch no longer retries a failed import, since its inputs already include the content fingerprint. With the active scene broken, the warning now appears once instead of several times a second (67 lines in one earlier run); restoring the file reloaded the scene in 0.17 s and republished the project. *Live check repaired (owner, 2026-11-27, option B):* the host takes `--no-warning-panel` (`ApplicationConfig::ShowWarningPanel`), which keeps problems in the log but off the screen; the live check, the benchmarks and the capture comparison pass it, and the live check waits for the current rejection wording. The unmodified live check then passed end to end in Debug: shader, vertex, compute, game-code, scene, PNG and FBX reloads (FBX 148 ms save to presented) and every rejection.

### B2, part 5 — material files and the keyed material table (2026-11-27)

Contract 6 and contract 1's record step, built:
- **`.ravenmaterial`** (`Private/Renderer/MaterialFile.*`, the extension decided by the owner on 2026-11-27): `raven-material 1`, the file's own `id`, `base-color` (four numbers, 0 to 64), `texture base-color <id>` and `lit`. Strict like `.ravensound`: an unknown, repeated or non-finite setting rejects the file with its line, and a reload keeps the last good version. `AssetKind::Material` is file-backed, carries its ID in its header and is a scene dependency, so content scanning, catalogs, scene loading (which also leases the material's textures), `stage-player` (`ExpandMaterialTextures`) and content watching all cover it. A material whose header names another ID than its record is refused.
- **The record** (`GpuMaterialData`, 64 bytes): base color, four texture elements, four sampler slots (the single clamp sampler until B3), flags (bit 0 lit), and a value offset and count for B4's values. `GpuScene.hlsli`, `GetBufferLayouts` and `Color.vert.hlsl` follow it. The rest of contract 1 (fragment inputs, `RavenFrame`, accessors) comes with B4's shaders.
- **The table** (`RenderWorldState.hpp`, `RenderWorld.cpp`): entries keyed by material file ID, or by an entity's inline values (color bits, texture, lit) when it has no usable file. Each entry holds the leases it was built from (the file and up to four textures), counts its objects, and returns its slot to a free list with its last user. Only a new key resolves leases, through one `RenderWorld::AssetResolver` that replaced the texture resolver. A reloaded file bumps its asset's revision (`AssetLease::GetRevision`); `Sync` rebuilds that entry's record, and a change of lighting rewrites the objects that use it, because their normal matrices depend on it.
- **Upload:** the GPU scene uploads the whole table when its buffer is new or must grow, and otherwise only the changed slots, as one copy region each. *Delegated change from the contract's "through Scatter":* a material edit changes a handful of 64-byte records, for which copy regions are simpler and as cheap; Scatter stays for object records.
- **Non-finite values:** an object whose `Tint` or inline color is not finite is hidden and logged once per entity; its values never enter the table.
- **Samples:** `Content/Materials/Paint`, `Grid` and `Signal` replace the generator's inline setups, with matching inline values as the fallback; the Puzzle, Collection, Physics and benchmark scenes were regenerated. Arena keeps inline values, so its determinism hash is unchanged.
- **Checked:** the 9 tests, including the new `SceneFileTests` case (a scene saved before the `Material` field loads its inline values unchanged, with no file); all six captures are bit-identical to B1's, now drawing Puzzle, Collection and Benchmark-500 through material files; staging Collection and Benchmark-500 copies the three materials and their textures. In a Debug session on Collection: editing Paint's color reloaded and changed the image; switching Signal to lit reloaded and rewrote its four objects (the samples' default light, ambient 1 and no sun color, draws lit and unlit alike, so this was confirmed from a temporary log); an unknown setting was rejected naming the file and line, keeping the last good version; restoring both files reloaded them.

### B3 — memory, the upload batch, the sampler and mip maps (2026-11-27)

- **VMA (FD-24):** v3.5.0, downloaded with the owner's approval and checked against the tag's blob IDs, vendored unmodified in `ThirdParty/VulkanMemoryAllocator` with `cmake/RavenVma.cmake` and `scripts/UpdateVma.cmake`. `VulkanMemory` (owned by `VulkanDevice`) is the only user; buffers, textures and the depth attachment allocate through it with their previous memory properties, and `VulkanResourceStats` gained the totals. Captures were bit-identical.
- **Upload batch (contract 5):** `VulkanUploadBatch`, recorded in [RendererDesign.md, R3](RendererDesign.md#r3--timeline-semaphore-frame-pacing-and-retirement). Texture creation no longer submits and waits; glyph pages are created cleared on the GPU instead of from a 4 MB zero buffer. Captures were bit-identical.
- **Sampler (FD-21):** one shared sampler, linear with mip blending, replaces the sampler every texture created; the textured pipeline's per-texture sets name it too. This also removes the 4,000-sampler driver limit found in B2 part 3: a temporary probe filled both bindless classes (4,031 content and 64 engine textures) with no validation error. Captures were bit-identical. *Delegated split:* the repeat sampler and the per-material choice through `GpuMaterialData::Samplers` come with B4, because choosing in the shader needs B4's fragment ABI v2; changing the sampler binding now would change the ABI ahead of that version.
- **Mip maps (FD-21):** content textures created from pixels get their full chain, blitted level by level with linear filtering in the batch after a format-feature check; engine textures (glyph pages, updated in place) keep one level. The four textured captures changed by design: 0.29–0.48% of pixels beyond 2/255, at distant textured meshes and the small demo sprites, which now show the texture's averaged color instead of aliasing specks. The capture baseline is now `m6b-b3-reference`; B1's stays as history.
- **Checked:** the 9 tests; the Debug live check with Vulkan validation and synchronization validation passed end to end, once with the batch and once with mip maps (shader, game-code, scene, PNG and FBX reloads and their rejections); a CI-equivalent check follows the commit. Measurement 6 (mip time per texture and texture memory) is taken at B8.

### B4, parts 1 and 2 — fragment interface v2 and material shaders (2026-11-27)

- **Fragment interface v2 (contract 1):** recorded in [GpuDrivenDesign.md, G4](GpuDrivenDesign.md#g4--bindless-lit-materials-behind-an-engine-header-q3): the material index and world position inputs, the frame uniform with `Time`, the material records and parameter blocks readable by fragment shaders, the sampler set (clamp, repeat) and the accessors; `ShaderInterface` checks every stage and `FragmentShaderInterface` is gone. The engine's lit shaders moved to it with bit-identical captures.
- **Parameters (FD-19, owner's texture-naming decision):** a material shader declares one struct of `float4` values and `RavenClampTexture` / `RavenRepeatTexture` textures, names it with `RAVEN_MATERIAL_PARAMETERS(Type)` and reads it with `RavenGetParameters(input)`; `RavenSample(texture, uv)` samples with the wrap the type names. `ReadMaterialParameters` reads the names and types from the compiled SPIR-V, which keeps them at every optimization level.
- **Shader assets (contract 7):** `AssetKind::Shader` (`.hlsl` with a sidecar, or precompiled `.spv`). Development compiles a shader when a scene loads it and again on every save, through `CompileHlsl`, the compile the engine's own programs now share; a candidate is checked against the lit fragment interface and reflected before it replaces the last good one. *Delegated change:* players get SPIR-V from `stage-player`, which compiles each shader into `<source>.spv` and records that file, instead of from a build rule; a build rule would put `.spv` files into development content, where the content scan expects sidecars. Players still ship SPIR-V only.
- **Material files:** `shader <id>`, `texture <Name> <id>` and `value <Name> x y z w`; the names are checked against the shader when the material is built, and a mismatch draws it with the engine's lit shader and one warning naming the setting. A material's dependencies (`ExpandMaterialDependencies`) are its shader and textures.
- **Table and pipelines:** each shader material packs its parameter block in the shader's order into `RenderWorld::State::Values`, aligned to its own size (`ValueOffset` and `ValueCount` in float4 units), uploaded whole when anything changes and compacted when moved blocks outweigh live ones. The material's pipeline key, from `VulkanContext::UseMaterialShader`, joins the draw-group key, so objects group by (shader, mesh) and each pipeline range draws with its pipeline; debug views keep their engine pipelines. A material or shader reload rebuilds the entry and regroups its objects when the key changes. Pipelines are rebuilt when the shader, the lit vertex shader or the attachment format changes, and retired through the timeline.
- **Pipeline creation:** measured on the main thread: 36–38 ms for the first build of a shader, 12 ms after a shader edit, under 1 ms when the driver's cache hits (the packaged player measured 0.4 ms). The load-time cost is accepted; off-thread creation and a pipeline cache wait for B8's numbers with more shaders (contract 7).
- **Sample:** `Content/Shaders/Stripes.hlsl` with `Content/Materials/Stripes.ravenmaterial` draws the Puzzle floor: world-space stripes over the repeating UV grid. The Puzzle capture changed by design; the capture baseline is now `m6b-b4-reference`, the other five unchanged.
- **Checked:** the 9 tests; in Debug with validation, a material value edit and a shader edit each reloaded live and changed the image, a broken shader was rejected keeping the last good, an unknown value name was reported and fell back, and restoring both files restored the image exactly, with no validation message; a `public-preview` player with no HLSL loaded Puzzle and built the shader's pipeline from its SPIR-V.
- **Includes (M8 V8, CQ2-RRES-06):** a material shader's watch follows the files its compile includes, engine headers such as `Raven/Material.hlsli` among them, so editing one recompiles the material shaders that use it as well as the engine programs. A failed compile keeps the previous include list. An offset material's vertex program compiles beside its fragment program, so both kinds import in about 130 ms in Debug (about 235 ms from save to publication with the 100 ms settle).

### B4, parts 3 and 4 — sampler choice and the vertex offset hook (2026-11-27)

- **Per-material sampler choice (from B3):** delivered by the texture-naming decision: each texture parameter's type (`RavenClampTexture`, `RavenRepeatTexture`) picks its sampler, and the material record's sampler slots carry it for `RavenMaterialTexture`.
- **The hook (contract 2):** a material shader defines `RAVEN_OFFSET_BOUND` (metres) and `float3 RavenOffset(RavenOffsetInput input)` (`RavenOffsetInput`: local and world position and normal, UV, color, material slot); `RAVEN_OFFSET_NORMAL` with `RavenOffsetNormal` returns new normals. The engine's lit vertex program (`Color.vert.hlsl`) runs it after the object transform and clamps it to the bound. Such a shader also gets a vertex program, compiled from its source followed by `Color.vert.hlsl` (`CompileOffsetVertex`), checked against the lit vertex interface; its bound is read back from specialization constant 1 and must be above 0 and at most 100 m. Players get it from `stage-player` as `<source>.vert.spv`. Materials without the hook keep the engine's vertex program, and their captures are bit-identical.
- **Culling:** draw groups carry the bound, the mesh table passes it in `Center.w`, and `Cull.comp.hlsl` grows each object's world-space extent by it, so an offset never moves a vertex outside the bounds culling tests.
- **Bindless stage visibility:** textures and samplers are visible to vertex programs too, because `Material.hlsli` declares them in every lit program and Debug compiles keep unused declarations; this was found in Debug, where the stricter vertex check had rejected the engine's own lit vertex program and the offset program. A hook may sample with `SampleLevel`.
- **Sample:** `Content/Shaders/Wave.hlsl` with `Content/Materials/Wave.ravenmaterial` on a decorative sphere in the Physics scene: vertical waves (an offset along split normals would crack a mesh at its seams, which the first version of the sample showed).
- **Checked:** the 9 tests; all six captures unchanged; in Debug with validation the sphere's offset animated, a bound of 500 m was rejected keeping the last good version, a new bound reloaded, and no validation message appeared.

### B5 — sprites on the GPU path (2026-11-27)

- **Sprites in the render world (contract 4):** the render world mirrors `SpriteComponent` with `WorldTransformComponent` beside the static meshes, following the sprite pool's change ticks and lifecycle journal; an entity may have a mesh and a sprite, each with its own slot. A sprite's object record is the normal 128-byte one. Its world rows include its size and pivot (`SizePivot`, multiplied with the world transform as the CPU path did), and, since sprites are unlit, its first normal row carries `UvRect`. *Delegated change:* this replaces the contract's parallel `SpriteData` stream, which needed its own buffer, upload and scatter for 16 bytes the record already had room for; a lit sprite later can derive its normal from the world rows.
- **Materials and groups:** a sprite's material is the inline entry of its texture on white, unlit, shared with equal inline mesh materials, so a texture used by many sprites is one entry. Sprites draw on one quad in the mesh pool (`VulkanContext::GetSpriteMesh`, named in `RenderWorld::Sync`) and group by blend class: the draw-group key gained a kind (mesh or sprite), and `Blend` is opaque, cut-out or blended.
- **Opaque and cut-out sprites** are culled on the GPU like meshes and drawn after the meshes by two sprite pipelines from one program pair (`Sprite.vert.hlsl`, `Sprite.frag.hlsl`): opaque as before (depth written, no alpha test), and `Cutout`, whose fragment specialization constant discards below alpha 0.5 (texel alpha times tint alpha).
- **Blended sprites** keep the exact order: every frame the renderer culls the visible ones on the CPU against the same quad bounds and sorts them by layer, order, far-to-near camera depth and first appearance (which replaces submission order for ties, the sprite pool's order at load). The sorted slots are written after the culled instance regions of the visible-slot buffer, and one instanced draw with the blend pipeline draws them all, since instances rasterize in order. Their groups get no indirect command.
- **Removed (no-throwaway rule):** `GatherSprites` and the per-frame sprite vectors, `VulkanTexturedDraw`, `VulkanTransparentDraw`, `TexturedVertex`, `VulkanTexturedMesh`, `CreateTexturedMesh`, the textured `DrawFrame` spans, `VulkanTexturePipeline`, `Texture.vert/.frag.hlsl`, the textured batches of the draw queue, the per-texture descriptor sets with their pools and the `DescriptorBindings`/`DescriptorPools` stats. The overlay and sprites share `Raven/Bindless.hlsli` (the array, the sampler set and `RavenSampleClamped`), which `Raven/Material.hlsli` includes; the comments that promised a shared instance format are corrected.
- **Behavior kept and changed:** a sprite without a usable texture, or with an unknown blend mode, draws nothing, as before. A non-finite tint or `UvRect` hides the sprite and is reported once per entity, like a mesh's tint, instead of the old per-frame count. A texture that could not be loaded is not retried until the sprite's texture changes or the scene reloads (the CPU path retried every frame). The frame trace's `sprites` column now counts the sprites in the render world.
- **Uploads without commands:** a world whose objects are all blended sprites has no indirect command, so the GPU scene now records its uploads whenever the world has objects, not only when it has commands.
- **Metrics:** draw calls count each indirect command once (mesh commands twice in the wireframe view) plus the blended draw, so the 3D benchmark's scenes now report 4 (6 in wireframe) instead of 2 lit commands and 4 textured batches; visible meshes count only mesh commands.
- **Checked:** the 9 tests; all six captures within the M2 tolerance against `m6b-b4-reference` (Gallery 426 pixels and Perspective 255 by at most 1/255, the sprites' transform now computed on the GPU; the rest unchanged), so the baseline stays; the Debug live reload check with validation; two Gallery variants captured in Release show `UvRect` frames, a cut-out quad 1.5 wide from its bottom-left pivot that draws at tint alpha 0.6 and vanishes at 0.4, and the blended order following `SortLayer` (the overlap matches the reference exactly when the red quad is on top and differs in 10,160 of 12,400 pixels when it is below); in Debug with validation, a game change stepping the blue quad through a sort order, opaque, cut-out with another texture and back to blended changed the image at each step, restored it exactly, and raised no validation message.
- **Measurement 5, the sprite budget** (laptop, Release, 60 Hz FIFO, B1's 10k scene minus its control, medians of three runs): CPU preparation 0.60 ms typical frame (p50) and 0.82 ms slow frames (p95), against 2.62 and 2.87 ms on the CPU path and the 1.0 ms budget; GPU 0.00 and 0.08 ms against 0.45 and 0.89 ms. The 2,648 instanced runs became two draws. Most of the CPU cost is the blended cull and sort (5,000 sprites): the first version, with double-precision planes and a field-by-field comparison, measured 1.01 and 1.19 ms; float planes and packed sort keys brought it within budget.
- **Not measured here:** the 50k mesh steady state, which B8's same-day A/B covers (measurement 1); the change adds only a pass over the sprite pool to the sync.

### B6 — runtime-only assets load in the background (2026-11-28)

- **Request (FD-22):** `Scene::TryUseAsset`, the path for asset IDs game code writes at runtime, now calls `AssetStore::Request` for an ID the scene does not hold. A resident asset is returned as it is; a new one is returned at once with `AssetLoadState::Loading` and no contents, and its file is read and decoded on the shared job system at background priority (`docs/JobSystemDesign.md`), so a frame never waits for a decode. Scene loads keep preloading every reference synchronously through `UseAsset`/`Acquire`, and `Acquire` finishes an asset that is still loading on the calling thread, so a scene that references it never starts with a placeholder. Without workers (tools) `Request` loads like `Acquire`. The store's destructor waits for running decodes.
- **Publishing:** `AssetStore::ApplyReloads`, already called once per frame between frames, publishes finished loads before watched reloads: the GPU resources are created (the texture's upload and mips go into the frame's upload batch), the asset turns Ready and its revision changes. That revision change is the one per-asset content event of B0 contract 5: a texture that arrives takes a new mesh or bindless element, never a rewrite of one in use. A failed decode turns the asset Failed with one warning; it keeps its placeholder until its scene reloads, when the preload retries it.
- **Placeholders:** a texture samples white (bindless element 0), in materials, sprites and UI images; a material file draws white, lit and untextured; a material shader draws with the engine's lit shader; a sound or clip is silent (the play call returns an empty handle without a warning); a mesh is neither drawn nor picked. The render world rebuilds a material entry when one of its texture leases changes revision (`MaterialEntry::TextureRevisions`), when its file arrives, or when its shader arrives (which regroups its objects); objects whose mesh was loading sit on `PendingMeshes` and are rewritten once it arrives or fails.
- **Mesh uploads join the batch (FD-22's "one per-frame upload batch"):** `VulkanMeshPool::Upload` records its copies into `VulkanUploadBatch` instead of a submission of its own, and the batch's closing barrier now also covers vertex and index input. Found by the probe below: publishing a mesh loaded in the background took 34 ms in Debug with synchronization validation, nearly all of it the separate submission; textures, already in the batch since B3, took 0.9 ms. Scene loads and FBX reloads use the same path.
- **Delegated choices:** the placeholder for a failed background material is the same white material, not the entity's inline values (switching keys after a failure would regroup objects for a data error); a texture that fails stays white, as the material rule already said for bad texture references.
- **Checked:** the 9 tests; all six captures unchanged; the Debug live reload check with validation (FBX and PNG reloads now go through the batch: their slowest frames, 33.6 and 35.5 ms in Debug, match B4's 32.9 and 49.0 ms, so their remaining cost lies elsewhere in reload, not in the upload); in Debug with validation, a game change writing a texture and a mesh no scene references loaded both in the background (decode 0.2 and 0.5 ms on a worker, publish 0.7 and 0.6 ms between frames), swapped them in, reused them on a second write without loading again, and raised no validation message.

### B7 — models with parts (2026-11-28)

- **Part tables (FD-23, contract 9):** a model's sidecar lists its parts, one `part "<name path>" <id>` line per mesh node in file order. A name path joins node names from the top level with `/`; a backslash escapes `/`, `#` and itself, an unnamed node is `(unnamed)`, and a second sibling with one name is `Name#2`. Each part is a mesh asset of its own (`AssetRecord::Part`), registered by the content scan and carried by a player's generated index (`asset mesh <id> "<file>" part "<name path>"`). The quoted path is a refinement of the contract's `part <name path> <id>`, since node names may hold spaces.
- **What each ID draws:** the file's own ID is every mesh of the file merged in model space, so a file with one mesh, and every reference made before B7, draws exactly as before (all six captures are unchanged). A part's ID is its node's mesh in that node's own space: ufbx's geometry-modifying space conversion folds the axis and unit conversion into the nodes, so a part placed by its node's transform lines up with the merged file. A file with one mesh gets no part table unless it already has one: its own ID is that mesh.
- **Import:** in development the content scan keeps every model's table in step with its file (`ImportModel`): a known name path keeps its ID, a new one gets a new ID, and a recorded part the file no longer has keeps its line and is reported with its old ID. `RavenSceneTool <Content> import-model <file>` does the same on demand, creating the sidecar of a new model, and exits with 2 while parts are missing. The scan reads node names only (ufbx without geometry).
- **Renames are reported, never silent:** a re-export that renames a part logs the new name path with its new ID and the old one as no longer in the file, with the repair command; the old part's reload fails with the same advice and keeps its last good mesh. `RavenSceneTool <Content> rename-part <file> "<old path>" "<new path>"` gives the new name path the old ID, dropping the one the importer generated, so every reference keeps working. *Delegated change:* the contract's repair was "one line" in the sidecar, but the importer has already added a line for the new name by then, so a hand edit would have to delete that line too; the command does both.
- **Hierarchy instantiation:** `ReadModel` (`Raven/Assets/Model.hpp`) returns the file's ID and its nodes, parents first, each with its name, transform in `TransformComponent`'s terms and part ID; a group node on the way to parts has none. Without an editor, generators build the entities: `SampleSceneBuilder::Model` adds one entity per node under a named group, with its parent, transform and, for a part, its mesh. Runtime spawning of a model waits for prefabs (FD-11).
- **Sample:** `SamplesTool create-cart-model` writes `Content/Meshes/Cart.fbx`, an ASCII FBX authored Y up in centimetres: a body and two axles with two wheels each (the wheels on both axles share names, told apart by their paths). The Physics scene shows it twice as decoration: the file's own ID on the left and the instantiated hierarchy on the right, with a differently tinted body.
- **Checked:** the 9 tests; all six captures unchanged; the Debug live reload check with validation; the two carts in the Physics scene line up; a renamed copy imported with two parts added and two reported (exit 2), and two `rename-part` calls restored the old IDs; in Debug with validation, a running Physics scene whose model was re-exported with renamed wheels reported both, kept drawing the last good wheels, and after `rename-part` republished the project with no further failure and no validation message; a packaged player with only the Physics scene read the part records from its index and drew both carts.
- **Not done:** materials and textures from the FBX file (parts take the entity's material, as meshes always have), skinning, and tangents (FD-26 notes they join with PBR).

### B8 — exit check (2026-11-28)

**Measurement 1, the 50k steady state** (`Benchmark-Windows3D.py scale --meshes 50000 --case auto-fifo`, Release, 165 Hz FIFO, 20% animated, scattered). A same-day A/B against a clean worktree of `473d96d`, the last commit before M6B's code, each build running its own benchmark script, three runs per set, in the order B8, M6C, M6C, B8:

| Set | FPS | CPU preparation p50 / p95 | World pass p50 | Render-world sync p50 | GPU p50 |
| --- | --- | --- | --- | --- | --- |
| M6C, two sets | 164.6–165.4 | 2.82–3.12 / 3.41–3.66 ms | 1.37–1.52 ms | 0.91–1.00 ms | 2.41–2.47 ms |
| **M6B, two sets** | **165.0** | **2.71–2.88 / 3.19–3.36 ms** | **1.36–1.42 ms** | **0.86–0.90 ms** | **2.46–2.47 ms** |

No regression: M6B is at or below M6C in every set, and every frame took under 5 ms of CPU. The draw count is 4 (2 mesh commands, the opaque sprites' command and the blended draw) where M6C counted 6.

**Measurement 2, every object moving (FD-27):** 121.2–124.9 FPS; CPU preparation 7.82–8.09 ms p50 and 8.71–9.00 ms p95, of which the world pass is 4.09–4.21 ms and the sync 2.31–2.41 ms. Unchanged since B2 part 4 (8.57–9.04 ms p95), still missing the 3.5 ms budget: FD-27's next step, tightening the single-threaded world pass and sync and then using the job system, is the open follow-up in TODO.

**Measurement 3, the render-world sync at 50k animated:** 0.86–0.90 ms p50, against M6A's 0.90–0.93 ms; the 0.27 ms was explained in B2 part 4 (change locality).

**Measurement 4, material and shader edits** (the live check, which gained a material file step and a material shader step with a rejected broken save; Release without layers, save to publication): material file 136 ms, material shader 238 ms, a broken material shader rejected in 200 ms with the last good kept, all within M5's 300 ms shader target; engine shaders 212–286 ms after the first edit of the run (472 ms, the same first-edit effect M5 recorded at 432 ms); PNG 222 ms and FBX 124 ms, within M5's no-regression records (640 and 141–173 ms). The Debug live check with validation passed with the same steps.

**Measurement 5, sprites:** recorded in B5: 10k sprites cost 0.60 ms CPU p50 and 0.82 ms p95 and about 0 ms GPU, within the 1.0 ms budgets.

**Measurement 6, mips and texture memory.** Two diagnostics were added for it and stay in the frame trace: `upload_gpu_ns`, the GPU time of the upload batches that completed since the previous frame (timestamps around each batch), and `gpu_memory_bytes`, the device memory allocated through the memory seam. A probe loaded a 2048 x 2048 texture at runtime (B6's background path), in Release without layers:
- **Memory:** device memory grew by 21.3 MiB: 16 MiB for the image and exactly a third more for its 11 mip levels.
- **GPU:** the one batch holding the copy and the mip chain took 2.0–2.3 ms in the last two runs and 6.7–7.4 ms in the first two; it runs once per texture, before the frame that first draws it.
- **CPU, main thread:** publishing took 3.0 ms as a player runs (no file watching) and 5.1 ms in development, against 25.1 ms first measured. Two fixes came from it: starting a development watch hashed the whole file on the main thread, so the hash is now computed where the file is decoded, on a worker (`ReloadOptions::BaselineHashes`); and every asset kept a copy of its file's bytes next to the watch's own, so assets now keep only the size and hash, which also halves the memory watched content costs. The sample textures are 64 x 64, so the samples' own mip work is negligible.

**Pipeline creation (contract 7):** with two material shaders, the four lit views and the three sprite pipelines, a material shader's pipeline builds in 0.2–2.4 ms and engine pipelines publish in 0.1–0.7 ms when the driver's own shader cache is warm; the 36–40 ms of B4 is the first build on a cold cache. *Delegated decision:* no `VkPipelineCache` and no off-thread pipeline creation yet: the driver cache covers repeat runs on the test laptop, and cold builds happen at scene load. Both come back if a measured scene, another vendor's driver or runtime-loaded shaders (B6) show a stall.

**Exit checklist:**
1. *Met.* Sprites run on the GPU path (B5) and two material shaders (Stripes, Wave) draw through their own pipelines (B4).
2. *Met.* The Cart model imports with stable part IDs, and a re-export with renamed parts is reported, with `rename-part` restoring the IDs (B7).
3. *Met for the sprites.* Against B1's captures the Gallery differs in 0.29% of pixels beyond 2/255, all on textured meshes (the far edge of the floor and the sphere's rim), from B3's mip maps, which changed every textured scene by design; no sprite pixel differs by more than 2/255. Against B3's baseline the Gallery passes.
4. *Met.* The live check reloads material files and material shaders, rejects a broken one keeping the last good, and B7's probe re-exported a model live.
5. *Met.* All six measurements are recorded above and in B5; no regression at 50k; Assemblies, Benchmark-500, Collection, Gallery and Perspective are within the M2 tolerance of B3's baseline, and Puzzle differs by its intended Stripes floor (B4), so the capture baseline stays `m6b-b4-reference`.
6. *Met.* The CI-equivalent check (fresh clone, vendored check, Debug and Release with warnings as errors, CPU tests) passes on the final commit.

**Joint review (2026-11-28):** the owner accepted M6B as built, with the delegated decisions above and in B4–B7. FD-27 (measurement 2) is the one target M6B leaves missed, as B2 found; the follow-up is in TODO.

### FD-27 follow-up — the world pass and the sync on the job system (2026-11-28)

Scheduled by the owner in the M6B joint review (decision 2: now, as its own step before the next milestone). FD-27's rule was followed: the single-threaded path first, then the job system.

**Where the time went.** An ignored probe (`out/probe-fd27`) loads the generated 50k scene with every pivot turning (`SamplesTool create-benchmark ... all`) and times the Samples rotator loop, `Scene::UpdateWorldTransforms` and `RenderWorld::Sync` outside the app; it reproduced the app's 4.2 ms world pass and 2.4 ms sync. Timing parts of the pass showed no single hot spot. The 100k entities each cost about 40 ns, spread over the lookups and the parent's world (scattered by the random-ID order, measurement 3 of B2 part 4), composing (about 1 ms of it is the pivots' sine and cosine) and the finite checks. Single-threaded attempts:
- *Cached dense positions per node:* no measurable change; not kept.
- *Branch-free finite checks:* slower (4.4 against 4.15 ms); not kept.
- *One depth's loop as its own function* (the shape the job system needs): 3.2–3.4 ms against 4.1 ms, kept.

**Built (delegated: business alignment and expandability, as FD-28 settled the threading):**
- **World pass.** `Scene::UpdateWorldTransforms(JobSystem* workers = nullptr)` splits each depth of more than 1,024 entities into runs of 1,024 over the host's job system (`ParallelFor`). A run reads the pools and writes only its own slots, worlds and change ticks; what changes structure or logs (dropping a world, adding a new one, recomposing an unrepresentable value in the direct order, reporting a detached root) is handed back and applied on the calling thread in run order before the next depth starts. Parents sit at smaller depths, so the runs of one depth never read each other's results.
- **Sync.** `RenderWorld::Sync(..., JobSystem* workers = nullptr)` places objects whose world alone changed on the workers in runs of 1,024 mesh-pool entries: their record, normal matrix and visibility (`Place`, shared with the full write). Every other write (mesh or material changes, objects hidden for non-finite values, which report themselves) stays on the calling thread, in pool order, as do the lifecycle journal, sprites and material upkeep.
- **Object upload.** When at least half the objects changed, `VulkanGpuScene` uploads the whole record array with one copy, instead of gathering the changed records, copying them again into the ring and scattering them on the GPU.
- An allocation failure inside a run is reported back and thrown on the calling thread: the world pass then recomputes everything next time, and the render world rebuilds (FD-06), as before.
- The host passes its job system; tools, tests and `GameSession`'s picking update pass none and run single-threaded. Game systems stay single-threaded (FD-28).

**Checked:**
- *Identical results.* The probe stepped the same scene on one thread and on the workers for 200 frames, both layouts (every pivot and one in five): every world matrix, render record and dirty list matched bit for bit, the first frame's world additions included.
- The 9 tests pass in Debug and Release, including the determinism check. The six captures are within tolerance of `m6b-b4-reference`. The live check passed in Debug with validation and in Release: without layers, material file 149 ms, material shader 228 ms, a broken material shader rejected in 212 ms, PNG 179 ms and FBX 137 ms, in line with B8.

**Measured** (probe, Release, 19 workers on the test laptop):

| Probe, 50k objects | World pass p50 / p95 | Sync p50 / p95 |
| --- | --- | --- |
| Every object, before | 4.05 / 4.53 ms | 2.27 / 2.64 ms |
| Every object, one thread, restructured | 3.22–3.40 / 3.71–4.11 ms | 1.98–2.13 / 2.37–2.66 ms |
| Every object, job system | 0.66–0.80 / 0.83–1.22 ms | 0.32–0.43 / 0.43–0.73 ms |
| One in five, before | 1.34 / 1.62 ms | 0.90 / 1.12 ms |
| One in five, job system | 0.32–0.46 / 0.48–0.65 ms | 0.14 / 0.24–0.26 ms |

**Measured in the app** (`Benchmark-Windows3D.py scale --meshes 50000 --case auto-fifo`, Release, 165 Hz FIFO, three runs per set). Each set built its snapshot and then waited three minutes before measuring. Sets measured right after the build were noisy: in five runs out of six with every object moving, the world pass took 1.8–2.0 ms instead of 0.7 ms, while the main thread's own sections were unchanged. The workers' runs took several times longer, which points to other load on the machine just after a full build (scanning the new files, presumably). Rerunning the same build later, without rebuilding, gave the fast figures, and settling before measuring made them repeatable. Opting out of Windows power throttling changed nothing and was not kept.

| Set | FPS | CPU preparation p50 / p95 | World pass p50 / p95 | Render-world sync p50 / p95 | GPU p50 |
| --- | --- | --- | --- | --- | --- |
| Every object, B8 | 121.2–124.9 | 7.82–8.09 / 8.71–9.00 ms | 4.09–4.21 ms | 2.31–2.41 ms | 2.58 ms |
| **Every object, follow-up** | **164.8–165.0** | **2.27–2.40 / 2.74–2.88 ms** | **0.67–0.73 / 0.93–1.02 ms** | **0.53–0.54 / 0.66–0.70 ms** | **2.95 ms** |
| One in five (scattered), B8 | 165.0 | 2.71–2.88 / 3.19–3.36 ms | 1.36–1.42 ms | 0.86–0.90 ms | 2.46–2.47 ms |
| **One in five, follow-up** | **163.1–165.4** | **1.38–1.48 / 1.67–1.85 ms** | **0.44–0.50 / 0.63–0.72 ms** | **0.28–0.32 / 0.45–0.51 ms** | **2.48–2.50 ms** |

**FD-27 is met:** with every object moving, slow frames cost 2.74–2.88 ms of CPU against the 3.5 ms budget, and every frame took under 5 ms; the usual case gained the headroom it lacked. The GPU rises from 2.58 to 2.95 ms with every object moving because 165 frames a second are now drawn instead of about 122, each with 50k changed records copied. The game's own rotator loop (0.5 ms with every object moving) stays single-threaded, as FD-28 decided for game systems.

## Measurements

| # | Measurement | Gate |
| --- | --- | --- |
| 1 | 50k animated steady state, same-day A/B against M6C | No regression beyond noise |
| 2 | 50k with 100% animated (FD-27) | Recorded; decides FD-27's next step |
| 3 | Render-world sync at 50k animated, against M6A's 0.90–0.93 ms p50 | The 0.27 ms found or explained |
| 4 | Material and shader edit, save to visible | Within the M5 asset targets |
| 5 | 10k sprites, cut-out and blended, CPU and GPU time | Budgets set from B1's baseline |
| 6 | Mip generation time per texture at load; texture memory | Recorded |

## M6B exit checklist

1. Sprites and one custom material shader run on the GPU-driven path.
2. A multi-object FBX imports with stable IDs, and a re-export with a renamed part is reported, not silently broken.
3. The Gallery's sprites on the GPU path match B1's captures within the M2 image tolerance.
4. Materials, shaders and multi-object models hot-reload with last-good recovery.
5. Every measurement above is recorded; the 50k steady state shows no regression; the 3D captures stay within the M2 tolerance.
6. CI passes with warnings as errors in Debug and Release.
