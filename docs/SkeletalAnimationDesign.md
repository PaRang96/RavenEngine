# Skeletal animation: design note

Status: **decided 2026-12-20** (owner: "Approve the recommendations"): AN-A (b), skinned characters with blending, root motion, events and attachments; AN-B (b), skinning once per frame in compute before culling; AN-C (c), ACL for compression and sampling with Raven's own runtime for the rest (first decided as (b), ozz-animation; reopened at the owner's request, "Consider acl", and changed to (c) the same day, owner: "ACL accepted"); AN-D (b), RPG and RTS scale with level of detail, with the proposed budgets to be confirmed by measurement; AN-E (b), a text animation-graph asset; AN-F (b), procedural test characters plus a few free (CC0) rigged characters; AN-G (a), built directly, Mac first, one joint review. Skeletal animation is in v1 from this decision (planning decision 10 amended). The downloads AN-C and AN-F need are still asked for one by one, with source and size, when their step comes. Written on the Mac (planning decision 21 as amended 2026-12-10); the budgets are the Windows laptop's, as for every milestone.

**Scale moved to [Crowds](CrowdsDesign.md) (owner, 2026-12-25).** AN-D (b)'s 2,000-unit row and its budgets, T11, T23's "until A6" and steps A6 to A8 as written below are replaced by that note and the roadmap's Crowds section. A4 and A5 are built as [CharactersDesign.md](CharactersDesign.md)'s steps CH1 to CH6 (owner, 2026-12-27).

Skeletal animation moves a mesh by a skeleton: each vertex follows a few joints (bones), each joint's movement comes from clips made in a modelling tool (walk, run, attack, idle), and clips blend into one another as a character changes what it does. Both target genres need it: an RTS's units march, fight and fall; an RPG's characters walk, talk and swing a sword ([VisualQualityDesign.md, section 2](VisualQualityDesign.md), "Characters"). Planning decision 10 put it after v1, keeping a designed route open ([ROADMAP, Not in v1](../ROADMAP.md#not-in-v1-2026-11-26)); its trigger, "a game needs animated characters", is what the target genres say, and the owner's order after M8 puts it after the editor and global illumination. **The owner's approval on 2026-12-20 moved skeletal animation into v1, amending decision 10.**

## 1. What exists (checked 2026-12-20, `master` at `744ef55`)

- **No animation code.** No joints, weights, skins, clips or poses anywhere in the engine, its shaders or its tools.
- **Import.** FBX through ufbx 0.23.1 and glTF through cgltf 1.15, both unchanged in `ThirdParty`. The FBX importer turns animation off (`ignore_animation`) and rejects a mesh with a skin ("expected a static mesh", `Assets/FbxMesh.cpp`); the glTF importer reads no joints or weights. ufbx already reads what is needed: skin deformers with per-vertex weights and bind matrices, bind poses, animation stacks, and baking them to sampled keys (`ufbx_bake_anim`). There is no cooked mesh format: players decode FBX and glTF at load.
- **Assets.** `Skeleton` and `Animation` are reserved asset kinds with no data, loader or file extension (`AssetKinds.hpp`). A model file's sidecar already lists sub-assets with their own IDs (its parts, M6B's B7), the pattern skeletons and clips can follow.
- **Vertices and draws.** One vertex pool and one index pool (R6) hold every mesh; `ColorVertex` is 60 bytes (position, colour, normal, UV, tangent). The pools cannot be written by compute today (no storage-buffer use). The GPU scene keeps a 128-byte record per object with no spare bytes, and groups draws **by mesh**: every instance of a mesh shares its vertex range and one indirect command, culled on the GPU per view (camera, four sun cascades, shadowed local lights, outlines, voxel levels).
- **Motion vectors** come from the object's previous transform applied to the same vertex (`Color.vert.hlsl`), so only rigid motion is tracked. The material vertex-offset hook (`RavenOffset`) moves vertices in the lit vertex program, with a bound added to culling.
- **Passes that draw meshes:** the depth prepass, the scene, the sun's cascades and the local lights' shadows (their own vertex program, `Shadow.vert.hlsl`), outlines, and GI's voxel copy (`Voxelize.vert.hlsl`). Each transforms the pool's vertices by the object's record.
- **Runtime.** Components are plain trivially copyable data owned by the host, so the game module reloads (no vectors in a component; a pose cannot live in one). Transforms have parents. Gameplay runs at a fixed 60 Hz tick and drawing interpolates between ticks (`TransformInterpolator`). The job system's `ParallelFor` serves engine work; game code runs on the frame thread only.
- **Physics.** Jolt 5.7.0. Kinematic colliders may follow a parent; joints and constraints are not exposed, so there are no ragdolls. Jolt's own skeleton, skeletal animation and ragdoll sources are vendored but unused.
- **Scale today.** The 50k field (50,000 meshes, 20% moving, 60 FPS) and Overlook's ten formations of 300 static units. No docs give a target for animated characters; the character mover was sized for "tens to a few hundred characters" (GameServicesDesign.md).

## 2. What animation must do for the target genres

| Need | RTS | RPG | So animation must |
| --- | --- | --- | --- |
| Count | Hundreds to thousands of units on screen | A few to tens of characters near the camera | Scale by level of detail: far units cheap, near characters full |
| Detail | Small on screen, read by silhouette | Close camera: faces, hands, cloth folds | Carry 60 to 150 joints near the camera, 20 to 40 far away |
| Blending | Walk, attack, die; formations in step | Locomotion that follows speed and direction, upper body doing something else | Crossfade, blend by parameters (speed, direction), layer with masks |
| Gameplay | Attack hits on a frame, units turning in place | Root motion for steps and dodges, weapon hits, footsteps | Send events at marked times; move the character by its clip when asked; stay deterministic for replays and lockstep |
| Attachments | Weapons, banners, riders | Weapons, shields, held items | Let an entity follow a joint, with its colliders |
| Iteration | — | — | Reload a changed model, clip or animation setup while running, as everything else reloads |
| Rendering | Shadows, GI, outlines on units | Shadows, GI, TAA without smearing | Draw a skinned character in every pass a static mesh is drawn in, with correct motion vectors |

## 3. How other engines do it

- **Unreal:** skeletal meshes, animation blueprints (state machines and blend graphs), montages, control rig and IK. Skinning in the vertex shader, or once per frame in compute (the GPU skin cache), whose output every pass then reads; the cache is what makes ray tracing and many passes affordable. Animation budget and update-rate optimisation reduce far characters' cost.
- **Unity:** `SkinnedMeshRenderer` with GPU (compute) skinning, Mecanim state machines and blend trees, and the Playables graph underneath. Crowds commonly use baked vertex-animation textures instead of skeletons.
- **Godot:** `Skeleton3D` with skinning in compute since Godot 4, `AnimationPlayer` for clips and `AnimationTree` for state machines and blend spaces, edited in the editor.
- **ozz-animation** (MIT, used by several engines and tools): a runtime library only. Skeletons, compressed clips, sampling, blending with joint masks, local-to-model conversion and two-bone and aim IK, written as data-oriented jobs over structure-of-arrays SIMD data; rendering and asset formats are the engine's.
- **ACL, the Animation Compression Library** (MIT, header-only, with its math library RTM): compression and sampling only. Clips are sampled at a fixed rate and compressed to an error bound measured on virtual vertices in object space (0.01 cm by default); decompression gives a whole pose or one joint at any time, at the same speed forwards, backwards or at random; additive clips in the conventions of both ozz-animation and Unreal; an optional database that streams quality tiers. It does no blending, masks, state machines, IK, root motion or events: those are the engine's. Shipped inside Unreal Engine 5 as its default compression. Version 2.2.0 (10 December, with RTM 2.4.0 of 1 November 2026); C++11 headers tested with Visual Studio 2022 and 2026 on x64 and ARM64, GCC and Clang on Linux, and Xcode 16 on ARM64 macOS, with SSE, AVX and NEON paths.
- **RTS crowds:** far units share poses (a few phases per clip, skinned once, drawn as many instances), update less often, or switch to vertex-animation textures with no skeleton at all.

What they share: compute skinning once per frame when many passes draw the character, state machines over blend spaces, an animation update spread over threads, and level of detail for crowds.

## 4. Constraints

- **60 FPS at high quality on the laptop at 2560 × 1440** (V-B), with GI on; animation adds to M8's and GI's frame, which leaves little room.
- **Scale stays:** the 50k field and Overlook keep their budgets; animation's cost grows with the animated characters, never with the static meshes.
- **The 128-byte object record does not grow, and the lit vertex interface stays** (B0 contract 3, FD-19): material shaders and their vertex programs keep working unchanged.
- **Determinism:** gameplay is deterministic per tick (seeded random streams, per-tick input records), which keeps replays and lockstep open. Animation that changes gameplay (root motion, events, joint-attached colliders) must be too.
- **Hot reload:** the game module reloads with its components; models, clips and the animation setup reload while running, keeping the last good version on error.
- **The Mac stays efficient:** each step is measured there before and after (as GI's guard), and tiers are not lowered to fit it (owner, 2026-12-11).
- **No throwaway, third-party code unchanged, threads studied per part,** as in every milestone. A new third-party library needs the owner's approval to download.

## 5. Owner decisions

These change what players and designers see, the frame budget, the milestone's size or its dependencies.

### AN-A — What this milestone covers · *decided 2026-12-20: (b)*

| Option | What it gives | Costs |
| --- | --- | --- |
| (a) Skinned meshes and clip playback | Characters play one clip at a time, crossfading when it changes | Locomotion pops between speeds; no upper-body actions while walking; game code does all the logic |
| (b) **(a) plus blending, root motion, events and attachments, recommended** | Blend spaces by parameters (speed, direction), layers with joint masks (upper body), additive clips, state machines, root motion, events at marked times, entities following joints | The usual set for both genres; IK and ragdolls wait |
| (c) (b) plus inverse kinematics and ragdolls | Feet on slopes, hands on objects, look-at; bodies falling physically | Adds Jolt's joints and constraints to Raven's physics, which today exposes none; a milestone's worth on its own |

**Recommendation: (b).** It covers what both genres need on screen; IK and ragdolls build on it without rework (section 7's last row).

### AN-B — Where skinning runs · *decided 2026-12-20: (b)*

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) In the vertex programs | No new pass or memory | Every pass skins again: depth, scene, four cascades, shadowed local lights, outlines and GI's voxel levels, up to about ten times a frame per character; joints and weights join the lit vertex interface, changing every material's vertex program and the shadow and voxel programs; motion vectors need last frame's pose in each |
| (b) **Once per frame in compute, before culling, recommended** (the route recorded in B0 and AA2-RND-09) | Each character's skinned vertices go to its own range of the vertex pool, which every pass then draws as an ordinary mesh: shadows, GI, outlines and material shaders need no change; motion vectors read last frame's skinned positions; the record and the lit vertex interface stay | Memory per character: its vertices (60 bytes each) plus last frame's positions (12 bytes); the vertex pool gains compute writes; one indirect command per skinned range |

**Recommendation: (b).** It is what the engine's contracts were kept for, and the many passes make it cheaper than (a) at any count.

### AN-C — The animation runtime · *decided 2026-12-20: (c) (first (b); reopened and changed the same day, owner: "ACL accepted")*

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) Raven's own | No dependency; shaped to Raven's data | Sampling, compression, blending, masks and IK written and tuned from scratch: months, and compression good enough for thousands of units is the hardest part |
| (b) ozz-animation (0.17.0) | MIT; a runtime library only, data-oriented and SIMD, with compression, sampling, blending with masks, local-to-model and two-bone and aim IK; the engine keeps import (ufbx, cgltf), assets, threads and rendering | Built as compiled libraries by its own CMake; its own math types and job layout beside Raven's; its compression removes keyframes within a tolerance along each joint chain, smaller wins than ACL's variable bit rates on long clips |
| (c) **ACL for compression and sampling, Raven's own runtime for the rest, decided** | MIT, header-only (no separate library to build); the strongest compression available, its error measured on the skin rather than per joint, the one Unreal ships; decompression of a whole pose at any time; updated this month. The runtime part (hierarchy, blending, masks, additive application, local-to-model, root motion, events, later IK) is written to Raven's tick, job system and determinism rules from the start, in structure-of-arrays form with RTM's SIMD types where it pays | About three to four more weeks than (b) across A2 and A4, for the runtime part; RTM's math types appear inside the animation code beside Raven's own (converted at its edges); compression speed at load is not yet measured (T3) |
| (d) Jolt's skeleton and animation (already vendored) | No new dependency; maps poses to ragdolls later | Built for ragdolls: plain keyframes, no compression, no blending graph or masks, not built for thousands of units |

**Decided: (c).** The part ACL covers, compression with a guaranteed error, is the part that is hardest to get right and least specific to Raven; the part it leaves (blending, masks, root motion, events) is the part that has to follow Raven's fixed tick, job system and determinism anyway, and is a few thousand lines of well-known code. Either way Jolt's ragdoll mapping stays available for the later ragdoll step. (b) was the cheaper start, about three to four weeks less.

### AN-D — Scale and budget (laptop, 2560 × 1440, high, GI on) · *decided 2026-12-20: (b)*

| Option | Targets |
| --- | --- |
| (a) RPG scale | 50 characters of up to 150 joints and 30k vertices, all at full rate |
| (b) **RPG and RTS scale with level of detail, recommended** | (a), plus 2,000 RTS units of about 40 joints and 2k vertices: near units at full rate, far units at a lower rate and sharing poses (a few phases per clip, skinned once, drawn as many instances) |
| (c) (b) plus crowds without skeletons | Over 10,000 units through vertex-animation textures; a later step on (b)'s data |

Proposed budgets with (b): animation on the CPU ≤ 1.5 ms on slow frames for the 2,000-unit scene (spread over the job system's workers, measured as the frame thread's wait); skinning ≤ 0.5 ms of GPU time; skinned vertices ≤ 256 MB; the whole frame ≤ 16.6 ms in both scenes (V-B, unchanged). Measured at A6 and A7 (section 7) and confirmed there, as GI-D was.

### AN-E — How designers set up animation · *decided 2026-12-20: (b)*

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) Game code only | Smallest: systems pick clips and weights | Every game rewrites state machines; designers need a programmer for each change |
| (b) **A text animation-graph asset, recommended** | States, transitions, blend spaces, layers and parameters in a text file that reloads while running; game code sets parameters ("speed", "attacking"); diffs and merges like the other text assets | No graph editor until the editor's panels exist (M10) |
| (c) (b) plus a graph editor panel now | Visual editing | Depends on M10's panels and look, which wait for the agency |

### AN-F — Content for building and review · *decided 2026-12-20: (b)*

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) Procedural test characters only | Generated by `SamplesTool` like the test room, deterministic, no download | Blocky figures; nothing like real art for the look review |
| (b) **(a) plus a few free (CC0) rigged characters with clips, recommended** | (a) for tests and captures; real rigs, weights and clips from common tools for the import checks and the owner's look review | A download (needs the owner's approval of the source) |
| (c) Characters the owner supplies | The game's own art style | Waits for them |

### AN-G — Build mode · *decided 2026-12-20: (a)*

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) **Built directly, Mac first, one joint review at the end, recommended** | As M9 and GI | The owner sees characters move only at the review, unless asked earlier |
| (b) A review after characters first move on screen (A3) | The owner judges the look before blending and scale | One more stop |

## 6. Delegated technical choices (recorded for confirmation)

| # | Choice | Reason |
| --- | --- | --- |
| T1 | Skeletons and clips are sub-assets of a model file, with IDs in its sidecar (`skeleton <id>`, `clip "<stack name>" <id>`), as parts are; `Skeleton` and `Animation` become scene-dependency kinds, staged for players with their model | One source file per character, as artists export it; the parts pattern already handles IDs, renames and staging |
| T2 | Import: up to 4 weights per vertex (the largest kept, renormalized), up to 256 joints per skeleton; clips baked by ufbx (or read from glTF) at 30 Hz, then compressed by ACL at load | The common limits of real-time engines; one sampling rate keeps the runtime simple, and compression keeps thousands of units in cache |
| T3 | No cooked format yet: models, skeletons and clips decode at load, as meshes do; a cache is added only if load times say so | Matches today's pipeline; measured at A1, where compression at load could prove too slow for large clips and bring forward a cache of compressed clips keyed by the source's hash (the asset records already carry input hashes, M5) |
| T4 | A skin stream beside the vertex pool: four joint indices and four weights per source vertex (8 bytes); `ColorVertex` unchanged | Only skinned meshes pay for it |
| T5 | Each visible skinned character gets a range of the vertex pool for this frame's skinned vertices and a buffer of last frame's positions; it is a mesh of its own in the GPU scene's mesh table, so it has its own indirect command, sharing its source mesh's indices. Pose-sharing units share one range and draw as instances | The per-mesh grouping then serves skinned characters unchanged; the record does not grow (B0 contract 3) |
| T6 | Motion vectors: a mesh-table entry may name last frame's positions; the lit vertex program reads them for such meshes instead of applying the previous transform | Correct TAA on moving limbs; the lit vertex interface (its inputs) is unchanged |
| T7 | Bounds: each clip's bounds computed at import; a character's bounds are its playing clips' union, used by culling, shadows and GI's moved-object changes (G5b). *Changed at A3 (T24): from the frame's own palette* | Conservative and cheap; no per-frame readback |
| T8 | Linear blend skinning with joint matrices, normals and tangents by the same matrices; dual-quaternion skinning later if shoulders and wrists need it | The standard, cheapest form; content shows whether more is needed |
| T9 | The animator's state (states, times, parameters) is a plain component, advanced on the fixed tick by an engine system, so root motion, events and joint-attached colliders are deterministic; poses are sampled each frame at the interpolated time into a host-side pose store, not a component | Gameplay stays deterministic and reloadable; drawing stays smooth at any frame rate |
| T10 | Pose sampling, blending and the joint matrices run on the job system's workers (`ParallelFor` over characters); the frame thread uploads the matrices into the frame's ring | The CPU cost spreads over cores; no game code on workers (FutureDecisions §11) |
| T11 | Level of detail: by size on screen, update every frame, every second or every fourth; far units snap to shared poses; characters outside every view keep their state but are neither sampled nor skinned | Keeps the RTS scene inside AN-D's budget |
| T12 | Attachments: a component makes an entity follow a joint; it moves on the tick for gameplay (kinematic colliders) and on the frame for drawing | Weapons, shields and riders without new physics |
| T13 | Reload: a changed model keeps its characters' state times (clamped to the new clips); a changed graph keeps the current state when it still exists | Edits show while running without resetting a scene |
| T14 | Debug views: joints as lines, the skinned bounds, the level of detail per character; the frame trace times sampling, the skinning pass and the upload | Each part has a debug view (M8's exit rule) |

## 7. Step order

| Step | Contents | Shown by |
| --- | --- | --- |
| A0 | This note, the owner's decisions (done 2026-12-20) | — |
| A1 | Import: skeletons, skins and clips from FBX and glTF as sub-assets (T1–T3); the procedural test characters; the joint view in the bind pose | A test character's and a real character's skeletons drawn over their meshes |
| A2 | The runtime: the animator component, clip playback and crossfades on the tick, the pose store, sampling on the workers (T9, T10) | Joint lines walking in place |
| A3 | Compute skinning: the skin stream, per-character ranges, last frame's positions, bounds, every pass drawing skinned characters (T4–T8) | Characters walking with shadows, GI, outlines and clean TAA |
| A4 | Blending: blend spaces, layers and masks, additive clips, root motion, events, the animation-graph asset and its reload (AN-E) | A character steering by speed and direction while swinging a sword |
| A5 | Attachments and joint colliders; the editor playing animation in edit mode; the remaining debug views | A sword following a hand and hitting on its event |
| A6 | Scale: level of detail and pose sharing, a 2,000-unit RTS scene and an RPG close-up scene; the Mac's measurements | The RTS scene's frame and animation times |
| A7 | Measurements on Windows against AN-D | Section 8's table |
| A8 | The exit check | Section 8 |
| Later | IK, ragdolls, crowds without skeletons, a graph editor panel (with M10) | — |

## 8. Budgets and exit checklist (Windows, minimum-spec laptop, 2560 × 1440, Release, high, GI on)

| # | Measurement | Target (with AN-D (b)) |
| --- | --- | --- |
| 1 | Animation on the CPU, 2,000-unit scene | ≤ 1.5 ms on slow frames |
| 2 | The skinning pass, 2,000-unit scene | ≤ 0.5 ms on slow frames |
| 3 | The whole frame, 2,000-unit scene and the RPG scene | ≤ 16.6 ms on slow frames (V-B) |
| 4 | Skinned vertex memory, 2,000-unit scene | ≤ 256 MB |
| 5 | Overlook, Hall and the 50k field with no animated characters | No regression against GI's exit numbers |
| 6 | A model, clip or graph edit while running | Shows within 1 s, the last good version kept on error |

**Exit checklist:**

1. A real rigged character imports from FBX and from glTF with its clips; a malformed one is rejected with a message and the last good version kept.
2. Characters walk, run and blend by speed and direction, act with their upper body while walking, and move by root motion; events fire on their marked frames, the same on every run of a replay.
3. Skinned characters cast shadows, take part in GI, show outlines and draw without TAA smearing on their limbs.
4. A weapon follows a hand, and its kinematic collider hits on the attack's event.
5. Every measurement above recorded and inside its target; the Mac measured before and after each step.
6. Each part has a debug view; validation clean; the captures rebaselined, with the new reference images reviewed by the owner.
7. A guide explains importing characters, the animation-graph format and level of detail for designers.

## 9. Risks

| Risk | Effect | Answer |
| --- | --- | --- |
| Skinned memory at RTS scale | 2,000 units × 2k vertices × 72 bytes is about 290 MB without sharing | Pose sharing for far units (T11), measured at A6 against AN-D's 256 MB |
| Determinism of sampled root motion | Lockstep or replays drift between machines | Root motion read from the clip's baked root track on the tick (T9), checked by replaying a recorded run at A4 |
| Content variety | Rigs from different tools break the importer (scale, axes, extra joints, more than 4 weights) | Real characters from more than one tool in A1 (AN-F), rejected with clear messages when unsupported |
| Bounds too small | Limbs cut off by culling or shadows | Per-clip bounds (T7); the bounds view (T14) |
| The M1's compute throughput | The Mac falls further below 60 FPS in the RTS scene | Measured each step and recorded as the Mac's limit; tiers are not lowered for it (owner, 2026-12-11) |
| A new dependency | Its updates and build on three platforms | Vendored unchanged like the other libraries, with a manifest; ACL and RTM are headers only (AN-C) |
| Raven's own runtime part (AN-C (c)) | Blending, masks and local-to-model for 2,000 units slower than a tuned library | Structure-of-arrays with RTM's SIMD types, timed at A2 and A6 against AN-D's CPU budget |

## 10. Implementation record

### A1 — Import (2026-12-20, built on macOS)

**Reading models** (`Assets/ModelFile.hpp`, with `FbxMesh.cpp` and `GltfModel.cpp` behind it):

- **Skeleton.** `ReadModelSkeleton` returns a model's joints, parents first, each with its name, name path and rest pose (translation, rotation, scale). A joint is a node a skin binds to, a node marked as a bone, or an ancestor of either. At most 256 joints (T2).
- **Clips.** `ListModelClips` names the clips: FBX animation stacks and glTF animations, named by `NameClips`, whose rule is a file format and never changes. Empty names become `(unnamed)`, repeats get `#2`, and `#` and `\` are escaped. `DecodeModelClip` samples one clip at 30 Hz, from its first frame to its last, which falls exactly on its end, as one pose per joint per frame. Clips are at most 300 seconds long. glTF's step, linear and cubic-spline curves are all read; channels on nodes outside the skeleton and morph-target weights are skipped. Clips stay raw samples here; ACL compresses them at A2, where they are first played, which moves T3's load-time measurement to A2 too.
- **Skin.** A skinned mesh decodes with an 8-byte skin stream beside its vertices (T4) and a palette: per entry, a skeleton joint and the inverse bind matrix from the stored vertices to that joint.
  - `PackSkinWeights` keeps a vertex's 4 largest weights and rounds them to 255ths summing to 255, by the largest remainder.
  - Entries with the same joint and bind merge. A vertex without weights follows the first joint, with a warning.
  - A static mesh merged into a skinned model binds rigidly to its nearest ancestor joint.
- **Spaces.** Skinning math runs in the space a part decodes in, where FBX bind matrices are already in metres. A merged FBX decode of a skinned file therefore uses part space too. The mesh, the skeleton and the clips of one file agree, and a test proves it: skinning the stored mesh with the rest pose gives the mesh back.
- **What is rejected or warned about.** FBX blend shapes and caches are now skipped with a warning, where before the whole file was refused as not static. A joint that does not inherit its parent's scale (segment scale compensation) also gets a warning. Over 256 joints, non-finite transforms and over-long clips are errors.
- **Fixed in passing.** glTF normals in a merged decode were transformed by the inverse of the node's matrix instead of its inverse transpose. That turned the normals of rotated nodes the wrong way. The fix changes the shading of glTF models whose merged nodes are rotated.

**Sub-assets (T1).**

- **Sidecar lines.** A model with joints gets `skeleton <uuid>` and one `clip "<name>" <uuid>` per clip in its sidecar. The IDs derive from the model's (`skeleton`, `clip/<name>`), as parts' do. A clip or skeleton the file no longer has keeps its line and is reported, so a rename is repaired by editing the name on that line. A model without joints records no clips (node animation is not skeletal).
- **Asset kinds.** `Skeleton` and `Animation` have project keywords and are scene dependencies. Their rows say they live inside a model file (`InsideModel`), so no sidecar or scan treats them as a file's own kind. An animation's record names its clip as a mesh part names its path. The word that does so is the row's `NameKey`, so a project or player record reads `animation <id> "Meshes/Walker.fbx" clip "Walk"`.
- **Loading.** The asset store loads skeletons and clips on the CPU (`AssetLease::GetSkeleton`, `GetAnimation`). They reload with their model file, as its meshes do.

**Showing them.**

- **Component.** `AnimatorComponent { AssetRef<SkeletonAsset> Skeleton }` puts a skeleton on the entity that holds a model's nodes. `ReadModel` names the skeleton, and the Samples scene builder adds the component. A2 adds what plays on it.
- **Joint view.** Shift+F10 turns on the joint view (T14). Each joint gets a line to its parent and an axis cross (X red, Y green, Z blue), in the rest pose for now. The lines are drawn over the scene through a second debug-line pipeline that skips the depth test, since joints lie inside their meshes. The developer line list became a `DebugLineSet` of depth-tested and on-top lines.
- **Mesh.** Skinned meshes still draw as stored, in the bind pose, until A3.

**The test character (AN-F).** `SamplesTool create-walker-model <file.fbx|file.gltf>` writes the walker. It has 11 joints and a body of boxes; its arms hang 20 degrees out and its knees blend half and half. It has two clips: "Walk" (1 s) and "Idle" (2 s), keyed at 30 Hz with known values. The same character is written as ASCII FBX (Y up, centimetres) and as glTF (Y up, metres, one embedded buffer). `Meshes/Walker.fbx` and `Walker.gltf` are in the Samples content, and the Physics scene places one of each (`character-fbx`, `character-gltf`).

**Checks.**

- `SkeletalImportTests` reads both files and checks the following against the walker's known answers, mapped by the one axis rule both formats now share: the joint paths and parents, rest positions, the bind-pose round trip (whole file and part), frame counts, and sampled joint positions mid-walk. It also checks the weight packing, the clip names, and the sidecar lines: derivation, round trip, a renamed clip, a lost skeleton, and rejected lines.
- Each check was shown failing once on broken input (rule 13): glTF's rotation axis mapping changed, and the clip ID prefix changed.
- Debug and Release: 15 of 15 tests pass; the platform check is clean.
- The joint view in the Physics scene ran under synchronization validation with no message.
- Scenes without animated characters do no new work (two empty line lists), so the Mac's showcase numbers are not remeasured.

**The real character (2026-12-20, built on macOS).** The owner chose KayKit's Adventurers pack (CC0, itch.io's free tier, 12 MB; owner: "Yes, download it", then "Add the Knight"), after Quaternius's Universal Animation Library and base characters, and Kenney's packs (all CC0, all made in Blender), and the engines' own mannequins (licensed for their own engine only). The Knight is in `Meshes/KayKit` as binary FBX 7400 and as glTF binary, unmodified, with the source, license and SHA-256 of each file in its README; the Physics scene places one of each (`knight-fbx`, `knight-gltf`), and the FBX, whose texture path is the artist's own, takes the glTF's material.

- **What the pack holds.** Six characters on one rig, Rig_Medium: 23 joints (24 with the armature node), at most 4 weights a vertex, every vertex's weights summing to 1, no blend shapes. The characters hold no clips. The pack's 26 clips (idle, walk, run, jump, hit, death, throw and others) are in two separate files on the same rig, over a mannequin mesh.
- **Import.** A throwaway probe over the importer read the Knight, the Barbarian and both clip files in both formats with no error: skeletons, meshes and all 26 clips. FBX and glTF agree in model space to the millimetre at rest and on frame 16 of Walking_A, though they split the hips' local transform differently. The Knight faces −Y with its right hand on −X, as the model front asks. `import-model` wrote both sidecars (9 parts and a skeleton each) and the glTF's material and embedded image.
- **Shown.** Both Knights draw textured, with Shift+F10's joints over their meshes in the bind pose; 15 of 15 tests pass in Debug and Release. The Physics scene with both Knights and the joint view ran in Release under synchronization validation with no message (2026-12-21).

**Open after A1.**

- **Clips from another file (for A2).** All six characters share the clip files' joint name paths and rest pose exactly, so those clips fit them unchanged; but each file lists its joints in its own order, so a clip must be matched to a skeleton by joint path, not by index. T1 assumes one source file per character with its clips inside, as the walker is; KayKit, Quaternius and Mixamo all ship clips apart from their characters. Playing a clip from another model file is put to the owner when A2 starts. *Decided 2026-12-21: (a) (owner: "approve a"), below.*
- **Pose clips.** A zero-length clip is 1 frame in glTF but 2 frames (1/30 s) in FBX, and the two formats list the clips in different orders.
- **More than one tool.** Every CC0 candidate found was made in Blender, so the risk table's "rigs from different tools" stays open.

**Facing across formats (decided 2026-12-20, owner: "accept a2").**

- **What was wrong.** Since glTF arrived (M8's V2), an FBX and a glTF of one character faced opposite ways. FBX kept Blender's world, as the coordinate contract asks, while glTF stood half turned against it.
- **The fix.** glTF now keeps Blender's world too: glTF (x, y, z) becomes engine (x, −z, y). The map is one table in `GltfModel.cpp` that points, matrices, rotations and scales all read. So a model's front faces −Y in both formats, the *model front* recorded in [CoordinateSystem.md](CoordinateSystem.md#world-axes). The reference forward stays +Y for cameras and engine APIs, as in Godot. A4's root motion and steering read a character's front as −Y.
- **Checks.** `SkeletalImportTests` now checks both files against one axis rule; restoring the old glTF map fails 4 of its checks.
- **Scenes.** The Materials and Sponza scenes turn their glTF models half round, so their views are unchanged. Their first frames match the old ones within the capture tolerance (`Compare-Captures.py`): 0.0013% and 0.07% of pixels beyond 2/255, against a 0.1% limit. The Physics scene's two walkers now face the same way.

**Clips from another file (decided 2026-12-21, owner: "approve a").**

- **The choice.** (a) A clip from any model file plays on any skeleton whose joints it names, matched by joint name path once, when the pair is loaded; a clip naming a joint the skeleton lacks, or a different rest pose, is refused with a message. (b), clips only inside their character's file, would have meant merging every downloaded character's clips in Blender first; (c), retargeting between different skeletons, stays for later, if content asks for it. Unreal (clips imported against a shared Skeleton, bound by bone name), Unity (generic rigs, bound by transform path) and Godot (animation libraries addressed by bone name) all play clips kept apart from their characters.
- **What changes.** T1 stands for where clips live: still sub-assets of the file that holds them. A file with clips and no mesh, as KayKit's are, is a model with a skeleton and clips only. What a character plays names those clip sub-assets, and the binding from clip joints to skeleton joints is built at load and on reload.
- **Content.** KayKit's Rig_Medium clip files, from the package already downloaded (README in `Meshes/KayKit`): `Rig_Medium_General` and `Rig_Medium_MovementBasic`, in FBX (2,382,700 and 1,821,068 bytes) and glTF (828,240 and 689,624 bytes). Added at A2, unmodified, with their hashes in the README.

### A2 — The runtime (started 2026-12-21, macOS)

- **ACL 2.2.0 vendored** (owner: "Yes, download ACL 2.2.0", 2026-12-21). The `v2.2.0` tag archive of `github.com/nfrechette/acl` (1,660,573 bytes; the earlier 6.4 MB figure was the unpacked tree), whose embedded commit equals the tag's. Only `includes/` and `LICENSE` are kept, 183 files, unmodified, in `ThirdParty/acl`, replaced only by `scripts/UpdateAcl.cmake`. Every file's blob ID in its `MANIFEST.txt` equals the one in the tag's own tree, and `scripts/CheckVendored.cmake` passes with 18 folders. Hashes and the update steps are in `ThirdParty/acl/README.md`.
- **RTM 2.4.0 vendored** (owner: "Yes, download RTM 2.4.0", 2026-12-21), ACL's math library, which its headers include and its interface speaks. The `v2.4.0` tag archive of `github.com/nfrechette/rtm` (420,536 bytes), the commit ACL 2.2.0 pins. `includes/` and `LICENSE`, 78 files, unmodified, in `ThirdParty/rtm`, replaced only by `scripts/UpdateRtm.cmake`; every blob ID equals the tag's, and `CheckVendored` passes with 19 folders.
- **Built in.** `cmake/RavenRtm.cmake` and `cmake/RavenAcl.cmake` make both header-only interface targets, private, system includes of RavenCore, with their versions checked against their own `version.h` and ACL refusing an RTM older than 2.4.0. RTM's SIMD comes from the compiler's flags alone: NEON on arm64, SSE2 on x86-64 (the player floor). Players ship both licenses in `Licenses/`. RavenCore exports none of their symbols.
- **`CompressedClip`** (`Private/Animation/CompressedClip.hpp`), the only file that includes ACL. `Compress(skeleton, clip)` takes a clip over its own file's skeleton, refuses joint paths that differ, missing or extra poses, a length that is not its frame count, and samples that are not finite, then runs ACL's recommended lossy clean-up and its default compression (variable bit rates). `Sample(time, poses)` writes one pose per joint, interpolated, with time clamped to the clip; it keeps no state, so workers can share a clip (T10).
- **Delegated choices, for confirmation.**

| # | Choice | Reason |
| --- | --- | --- |
| T15 | Precision 0.1 mm, measured 3 cm from each joint (`ClipPrecision`, `ClipShellDistance`) | ACL's defaults (0.01 cm at 3 cm), in Raven's metres |
| T16 | Raven's shorter last frame (at the clip's end, T2) is stretched onto ACL's even last frame at sampling, not resampled | ACL samples at one rate throughout; both then interpolate between the same two frames, exactly |
| T17 | Joints left at rest compress to ACL's identity defaults; the rest pose as the default, which would store even less, waits for a measurement at A6 | Correct as is, and the walker's clips are already 11 to 34 times smaller |
| T18 | ACL's and RTM's checks abort in Debug and are off in Release; ACL's own allocator (`ansi_allocator`) for the work buffers | Misuse stops at once while developing; players pay nothing |

- **Checked (Mac, 2026-12-21).** `ClipCompressionTests`, new: both walker files' two clips, compressed 13,640 → 1,200 and 26,840 → 790 bytes (FBX; glTF alike). The largest error is 0.097 mm at the frames and 0.087 mm between them, against the raw samples and their interpolation, with the limit at twice the precision for Raven's own float products. A 1.01 s clip reads back its time within 0.05 mm everywhere, and a pose clip reads its one frame at any time. Removing the last-frame mapping makes that check read 7 mm and fail. Debug and Release build with no new warning; 16 of 16 tests pass in both; `Test-Live3D.py macos-release` passes.
- **Clips play (2026-12-22).** The pack's two Rig_Medium clip files, in both formats, are added unmodified beside the Knight (`Meshes/KayKit/README.md`). An animation asset now loads as an `AnimationClip` (`Private/Animation/AnimationClip.hpp`): its file's joint paths and rest pose and the clip compressed, on the loader, from the file's own skeleton (T3). `BindClip` matches a clip to any skeleton by joint name path, decided (a), and refuses with a message a clip that names a joint the skeleton lacks or was made on another rest pose; `SampleBound` samples it and writes only the joints it names, so the others keep their rest. `ReadModel` lists a model's clips by name and ID.
- **The animator.** `AnimatorComponent` gains the clip playing, its time, a speed, looping, and a crossfade (the clip fading out, its time, and the fade's progress and length); `PlayClip(animator, clip, fadeSeconds)` starts one. `StepAnimators` advances every animator on the fixed step, after physics (T9). Each frame, after the world transforms, a `PoseStore` in the host samples every character a step's fraction behind the last step, as interpolated transforms are drawn (the last step's when the simulation is stopped or paused), blends a crossfade, and computes the joint matrices, one character per job on the workers (T10). The joint view (Shift+F10) draws those poses. In the Physics scene the walkers play their own Walk and each Knight Walking_A from `Rig_Medium_MovementBasic` in its own format.
- **Delegated choices, for confirmation.**

| # | Choice | Reason |
| --- | --- | --- |
| T19 | A rest pose matches within 1 mm, 0.01 rad and 0.001 in scale (`RestPositionTolerance`, `RestRotationTolerance`, `RestScaleTolerance`) | Exporters round; a real mismatch is larger (FBX and glTF turn the KayKit root by 1.5708 rad) |
| T20 | The pose store keeps a binding for each skeleton and clip pair in use, made on the frame thread and dropped when no character uses it; a refusal is logged once per pair, and the character stands in its rest pose | Binding is a map lookup per joint, not per frame; a reloaded clip or skeleton is a new pair |
| T21 | A crossfade is two clips with their own times, blended linearly (rotations by normalized lerp on the shorter arc); both run at the animator's speed and looping; a crossfade from the rest pose is a cut | The simplest blend that A3's graph builds on; its blend spaces and masks come there |
| T22 | Without a cache, a clip compresses each time it loads (T3 kept) | Measured below: all but one KayKit clip take 1–4 ms |

- **T3 measured (Mac, Release, `AnimationRuntimeTests`).** Decoding and compressing each file's clips, all of them: `Rig_Medium_MovementBasic` 11 clips, 36 + 16 ms (FBX) and 8 + 16 ms (glTF); `Rig_Medium_General` 15 clips, 71 + 398 ms (FBX) and 13 + 151 ms (glTF). One clip, `Spawn_Air` (40 frames), takes 194 ms in FBX and 71 ms in glTF; every other takes at most 3 ms. Its cause is not yet looked at. A clip is its own asset and loads in the background, so the scene waits only on those it preloads. The clips are 7.6 to 9.3 times smaller compressed (487,680 → 63,750 bytes for General's FBX).
- **Checked (Mac, 2026-12-23).** In a clean checkout with only these changes, Debug and Release build, pass 17 of 17 tests and pass `Test-Live3D.py`. `AnimationRuntimeTests`, new: Walking_A bound to the Knight puts every joint where it is on the clip file's own skeleton, in both formats; a missing joint and another rest pose are refused; clip time, blending and `PlayClip` are checked. `StepAnimators` and `PoseStore` have no test of their own; they were seen running in the Physics scene, whose joint lines walk in the joint view. The meshes stay in the bind pose until A3.
- **Timed (Mac M1 Pro, Release, 2026-12-23; section 9 asks for it at A2).** `AnimationBenchmark` (`Tests/Benchmarks`) poses 2,000 Knights of 24 joints on 9 workers and the frame thread, 600 frames: 0.26 ms median with one clip each (p95 0.31), 0.31 ms with half of them in a crossfade (p95 0.33), 1.15 ms on one thread. It times the posing alone, not finding the characters; the laptop's numbers are A7's.

### A3 — Compute skinning (2026-12-23, built on macOS)

- **What it does.** Characters draw in their poses, in every pass: depth, shadows, GI's voxels and probes, outlines and the lit scene. A "Skinning" pass runs first in the frame, one compute dispatch for all of them (`VulkanSkinning`, `Shaders/Skinning.comp.hlsl`), and writes each skinned mesh's vertices into a range of the vertex pool that belongs to its entity (T5). Everything after it draws that range as an ordinary mesh.
- **On the CPU.** After the poses, `SkinnedMeshes` finds the skinned meshes each character wears, down to the next character, and writes their palette matrices and bounds into the render world on the workers. A mesh binds to its character's skeleton by joint name path, as clips do; one that names a joint the skeleton lacks is reported once and stays in its bind pose. The frame trace has an `animation_ns` column for the poses and the skins, which `world_ns` no longer includes (T14).
- **Motion vectors (T6).** The pass keeps where each vertex was in the last frame; the lit vertex program reads it for skinned meshes and then applies the previous object transform.
- **GI and the mesh table.** A pose that moved is a changed place (G5b), not a new world: only a change to a mesh that objects share, or a mesh's own reload, restarts the probes. A character that appears or leaves no longer does.
- **Delegated choices, for confirmation.**

| # | Choice | Reason |
| --- | --- | --- |
| T23 | Every posed character is skinned, seen or not, until A6's level of detail (T11) | Shadows and GI see characters the camera does not; choosing which to leave out belongs with T11 |
| T24 | Bounds come from each frame's palette: the box of the vertices each joint moves, carried by its matrix (T7 changed) | Always holds the vertices, blends, layers and later IK included, and is tighter than a union of whole clips; it falls out of the matrices already computed |
| T25 | A mesh's palette keeps only the joints that move one of its vertices | Files list the whole skeleton for every part: the Knight's nine parts drop from 207 matrices a frame to 25, and posing 2,000 of them from 1.43 to 0.23 ms |
| T26 | When the vertex pool has no room, a character stays in its bind pose and that is logged once | The scene keeps running |

- **Checked (Mac, 2026-12-23).** Debug and Release pass 17 of 17 tests and `Test-Live3D.py`, `Test-Editor.py` passes in Release, and the Physics scene is clean under synchronization validation. `AnimationRuntimeTests` checks, for the Knight and the walker in both formats, that the rest pose gives the stored mesh back (within 0.003 mm), that every vertex stays inside its bounds through a walk, that palettes hold no unused joint, and that a missing joint is refused; each check was seen failing on broken code. On screen, skinning with identity matrices matches the unskinned mesh (7 of 11 million colour values differ by more than 8 of 255), and turning the previous positions off brings back jagged edges and smearing on a walking Knight. `SkinnedMeshes` and the GPU pass have no automated test of their own.
- **Cost (Mac M1 Pro, Release, high, GI on, 3840 × 2160).** No change without characters: Overlook 50.3 ms a frame against 50.2 before, Hall 65.3 against 65.5.
- **Open for A6: 2,000 full-detail Knights are over AN-D's budgets.** A scratch scene of 2,000 Knights (nine parts, 6,235 vertices and 5,800 triangles each, about three times AN-D's unit), none of them shared or simplified:

| | Measured | AN-D |
| --- | --- | --- |
| Animation on the CPU | 2.2 ms median, 2.7 ms p95 | ≤ 1.5 ms |
| Skinned vertices with previous positions | about 900 MB (6,235 × 72 bytes × 2,000); device memory grew from 915 to 2,034 MB, the pools' spare room included | ≤ 256 MB |
| Recording the draws | 26 ms; 0.3 ms before A3 | — |
| Whole frame | 139 ms; 98 ms before A3, drawing the bind pose | ≤ 16.6 ms |

  The recording time is the Mac driver's: each skinned part is an indirect command of its own (18,000 here), and KosmicKrisp walks them one by one on the CPU. Windows' drivers are expected to take them as one call; not measured. A6's shared poses, drawn as instances (AN-D (b), T5), cut all four; merging a unit's parts into one mesh cuts the draws ninefold. The skinning pass's own GPU time was not measured: the Mac's timestamps did not time compute passes then. Both Mac drivers time them now (KosmicKrisp since the render graph resets each timestamp query just before it is written), so the number no longer has to wait for Windows (A7); it has not been taken there for this scene.
- **The 2,000 Knights on Windows (2026-12-25).** The laptop, Release, 2560 × 1440, high, GI on, every Knight on screen; medians, in ms. The rows after the first change one thing each in scratch copies of the scene.

  | 2,000 of | Vertices, triangles each | Draws | FPS | GPU | Skinning | Shadows | Depth and scene | CPU preparation |
  | --- | --- | --- | --- | --- | --- | --- | --- | --- |
  | The Knight as it is | 6,235, 5,800 | 18,031 | 28 | 23.4 | 5.3 | 5.2 | 8.3 | 8.5 |
  | One mesh instead of nine | 5,328, 5,800 | 2,023 | 29 | 24.3–25.3 | 5.6 | 5.5 | 8.7–9.1 | 5.1–5.3 |
  | The Knight, never animated: one shared pose, instanced | 6,235, 5,800 | 31 | 54 | 14.8 | 0 | 4.5 | 7.9 | 0.9 |
  | One mesh, simplified | 1,571, 3,343 | 2,023 | 42 | 15.6 | 3.0 | 3.4 | 5.9 | 4.8 |
  | One mesh, simplified further | 501, 1,456 | 2,023 | 64 | 8.7 | 1.6 | 0.8 | 2.1 | 4.3 |
  | That mesh, never animated | 501, 1,456 | 23 | 89 | 6.9 | 0 | 1.4 | 3.2 | 1.5 |

  - **Geometry is the cost.** 12.5 million skinned vertices a frame, drawn again by the depth, scene, shadow and voxel passes, for figures under about a hundred pixels tall. Skinning is as slow without reading the palettes (5.9), so their place in the upload ring is not the cause; writing only positions takes 3.2.
  - **Pose sharing alone does not reach 60 FPS** with these meshes: the never-animated row is its best case. A6 needs simplified meshes for small characters, which T11 does not have. The simplified meshes here are crude vertex clusters made to measure cost, not to look right.
  - **Slow frames** are 7 ms above typical ones: with every pose moving, GI's voxel refills go from 1.3–2.7 ms to 8.8.
  - **The present mode matters.** These rows use Mailbox, where the driver holds the frame thread in the present call until the GPU is done, so CPU and GPU times add up. With Fifo, the default, they overlap: 32–35 FPS as it is, 77 with the most simplified mesh (12.7 typical, 15.0 slow).
- **Closed 2026-12-27.** Picking, the editor's selection and the view of the skinned bounds (T14) follow the pose ([CharactersDesign.md](CharactersDesign.md#11-ch5-picking-the-pose-the-preview-and-the-views-built-2026-12-27)).
- **Next.** A4, blending. Until its events, game rules ask `ClipPassed` and `ClipEnded` for a moment in a clip ([CrowdsDesign.md](CrowdsDesign.md), section 10).
