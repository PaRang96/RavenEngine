# Crowds: design note

Status: **CR0 to CR2 built, 2026-12-25; the owner accepted the look of CR2's LODs the same day ("looks good to me"). CR3 built the same day, gate passed; the owner accepted the look of its shared-pose crowd ("Looks good, go on"; section 7). CR4 built the same day; the owner saw shadow jitter and doubted GI; three causes were fixed, and the owner accepted the look the same day. Its exit stays open (section 8).** The owner approved the direction and the start ("great, start the process"). Decisions 1 to 5 and 8, the frame budget and the exit are in [ROADMAP.md, Crowds](../ROADMAP.md#crowds) and are not repeated here. The assistant builds it (owner, 2026-12-25: "next pieces will be built by you"). Still missing from CR0: a specialist's answers to the [problem statement](https://claude.ai/artifact/SWphqaB3GCjbdXgsQyVpQ6), if the owner gets them.

**Goal:** 5,000 animated units fight at 60 FPS on the minimum-spec laptop at 2560 × 1440, high, GI on, in a design that can grow to 10,000.

**Idea:** cost follows what is on screen and what differs, not the number of units.

## 1. First results

All on the laptop, Release, 2560 × 1440, high, GI on, Fifo, with scratch copies of the Physics scene. No engine code changed.

### CR1: does cost keep falling with triangles? Yes, the gate passes

5,000 Knights, merged into one mesh, frozen in one shared pose, nearly all in view. Milliseconds, typical / slow (the slowest 5% start here).

| Triangles per unit | Depth and scene | Sun shadows | Whole GPU frame |
| --- | --- | --- | --- |
| 5,800 | 18.8 / 19.7 | 12.5 / 12.9 | 34.3 / 35.9 |
| 1,370 | 7.7 / 8.2 | 4.3 / 4.6 | 14.7 / 15.3 |
| 395 (first run) | 2.4 / 3.1 | 1.3 / 1.4 | 6.5 / 7.0 |
| 395 (second run) | 2.5 / 3.3 | 1.3 / 1.5 | 6.6 / 7.3 |
| 117 | 1.1 / 1.8 | 0.3 / 0.4 | 4.1 / 4.6 |
| One unit, for the scene alone | 0.5 / 0.5 | 0.1 / 0.1 | 2.7 / 2.8 |
| *Budget* | *5.5 slow* | *2.0 slow* | *14.0 slow* |

- About 400 triangles a unit on average fits both rows with room; 1,370 fits neither. The average that must be reached lies between them.
- The cost per pixel is not the limit here, so CR4 keeps its shape (risk 2 of the plan).
- **What this does not show:** different poses, movement, the close view or combat. The simplified meshes come from a crude tool: they cover about the same area as the Knight, but their colours and shapes are wrong. Whether levels look right is CR2's question.

### Movement and combat: an early speed test

CR5 to CR7 had no numbers at all, so a stand-alone test ran before the drawing work. Each step rebuilds the grid, finds targets for an eighth of the units, follows a group field around pillars, separates and avoids neighbours, applies hits and reinforcements, and reads the ground height. It runs on the engine's `JobSystem` with 19 workers, one step every 16.7 ms for 20 seconds; about 1,000 of the 5,000 (1,300 of the 10,000) are striking at any moment.

| One step, typical / slow | 5,000 units | 10,000 units |
| --- | --- | --- |
| Movement (grid, steering, ground height) | 0.9 / 1.8 ms | 1.3 / 2.6 ms |
| Targets and hits | 0.3 / 0.6 ms | 0.5 / 0.9 ms |
| **Whole step** | **1.2 / 2.1 ms** | **1.8 / 3.0 ms** |
| The same on one thread | 2.7 / 3.5 ms | 6.5 / 9.3 ms |

(The first two rows add the parts' own times, so their slow values are upper bounds.)

- The step budget of 3.5 ms looks reachable for 5,000. The workers and one thread gave the same result bit for bit, at both sizes.
- **What this does not show:** reading and writing the Registry, real game rules, path searches, Jolt, or workers shared with animation and rendering. Slow steps may pass the 1.5 ms movement row, so CR5 still has to earn it.
- The source is `out/suggestions/crowds/movement-speed-test.cpp`, for CR5 to start from or discard.

## 2. Design

The reasoning behind each choice is in the plan redesign (`out/suggestions/EnginePlan-redesign.md`, section 4).

| Part | Design |
| --- | --- |
| Tiers | Hero (large on screen, or marked by the game): own pose every frame, up to about 150 units. Crowd: a simpler LOD, cached pose. Far: the simplest LOD, cached pose at a lower rate. The game sees one unit in every tier |
| LODs | Made at import, about five a model, each a half to a third of the one before; artist-made LODs win. Parts that share a material merge into one mesh. For every mesh, not only units. Defined in [section 6](#what-a-lod-is) |
| Choosing a LOD | On the GPU, in `Cull.comp.hlsl`, per view by size on screen. Shadow views pick a simpler one |
| Poses | A cache of skinned LODs: one entry is a model, a LOD, a clip and a frame at 30 a second. Compute skinning fills an entry when first needed; units showing it are one instanced draw |
| Shadows | Simpler LODs; a cascade skips casters smaller than a few of its texels |
| GI | Crowd and far units receive bounced light and stay out of the voxel copy (owner decision 3) |
| Movement | Plain arrays and one grid behind `MoverComponent`; one path per group, followed as a shared field |
| Combat | Rules stay game code over batched grid queries. Movement runs every step; choosing targets is spread over steps by persistent ID |
| Repeatability | Each worker writes only its own units; results merge in persistent-ID order |

## 3. Points each step must settle

Found by checking the plan against the code.

| # | Point | Step |
| --- | --- | --- |
| 1 | **Motion vectors for cached poses.** TAA needs where each vertex was in the last frame. Today that belongs to the mesh (`RavenMeshData.PreviousPositions`), but units sharing a pose may have come from different ones. Suggested: the previous object record already names its mesh, so the vertex program can read the previous entry's vertex when both entries have the same LOD, and use the unit's movement alone when the LOD changed | CR3 |
| 2 | **Poses at 30 a second under 60 FPS.** A pose holds for two frames. Judge it near the hero line, where units are largest | CR3 |
| 3 | **Memory with eight unit types.** The plan estimates under 100 MB a type for every clip, so eight could pass the 0.5 GB limit without the cache's size limit. Record what happens when the poses in use do not fit | CR3 |
| 4 | **How many draws remain.** Each entry in use is a draw in every view. Eight types with many clips at once share less than one marching army | CR3 |
| 5 | **Units changing entries.** Most crowd units change mesh group every second frame, which reaches the render-world sync and the command templates | CR3 |
| 6 | **An attack clip and a weapon.** The Knight's 26 clips have walks, runs, hits, deaths and a throw, but no melee attack, and the model holds no weapon. A download needs the owner's yes | Before CR7 |

## 4. Order and stop points

The steps are the roadmap's CR0 to CR9, with three changes from the owner's go-ahead on 2026-12-25:

1. **CR1 was a stop point,** and it passed (section 1).
2. **CR5's benchmark runs beside CR2 to CR4** instead of after them. It needs no graphics, and the plan already gives it to the Mac. It grows from the early test by adding Registry access and group paths.
3. **CR3 starts with a look check.** A rough crowd with shared poses, 30 poses a second and cuts between clips is shown to the owner before the cache is finished. If it looks like a drill team, the tiers change first.

## 5. The Battle scene and its harness (CR0)

Built 2026-12-25. One command, from the Visual Studio x64 developer shell:

```powershell
python scripts/Benchmark3D.py battle <label>
```

It builds Release, writes the two scenes into a copy of the runtime under `out/benchmark-battle-*`, runs each view for 20 seconds and prints the roadmap's budget table: typical, the slowest 5%, the slowest 1%, and `over` where a row misses. `--view high|close`, `--seconds` and `--repeats` narrow or lengthen it; `--frozen` leaves out the skeletons, so drawing is measured alone; `--lod-error <pixels>` overrides how far a simpler LOD may stray (0 draws every mesh in full); `results.json` keeps every value.

- **The scene.** `SamplesTool create-battle <output> <high|close> [frozen]`: two armies of 2,500 Knights facing each other, each Knight one merged mesh since CR2, 50 ranks by 50 files at 1.2 m, each unit up to 0.2 m off its place and starting its walk at its own time. The file is the same on every run. It is generated, never tracked (9 MB).
- **Two cameras.** `high` sees all 5,000 units. `close` stands at the end of the front line, with a few units filling the screen and about half the armies in view.
- **Fixed conditions.** FIFO, high, TAA, GI on, and render scale 1, so the automatic render scale (macOS, 2026-12-25) cannot hide a miss.
- **A run is refused** when the camera moved. A key or a mouse drag that reaches the window does that, and it happened in the first try. Units keep their places for now; CR5 must replace this check, because moving units change what is in view.
- **Unnamed passes count.** A new render pass lands in the last GPU row, and a renamed one stops the run.
- **Not in it yet:** movement, hits and reinforcements (CR5 to CR8). "Simulation" is only the engine's own steps today.

### Numbers before any Crowds work (2026-12-25)

The laptop, Release, 2560 × 1440, one run of 20 seconds a view, no Crowds work in the engine yet. Milliseconds, typical / slowest 5% start here.

| Row | High view | Close view | Budget (slow) |
| --- | --- | --- | --- |
| **Frame** | **63.8 / 76.2** (15 FPS) | **52.4 / 68.1** (19 FPS) | **16.6** |
| GPU: skinning | 12.2 / 15.8 | 12.1 / 14.9 | 0.8 |
| GPU: depth and scene | 21.2 / 22.3 | 13.9 / 14.5 | 5.5 |
| GPU: sun shadows | 20.9 / 22.0 | 15.2 / 16.1 | 2.0 |
| GPU: GI voxel copy | 4.8 / 17.2 | 3.3 / 22.1 | 0.5 |
| GPU: GI probes and reflections | 1.2 / 1.3 | 1.2 / 1.2 | 2.0 |
| GPU: everything else | 1.7 / 1.8 | 1.7 / 1.9 | 2.0 |
| GPU: whole frame | 63.5 / 75.8 | 52.3 / 68.0 | 14.0 |
| CPU: simulation | 1.1 / 1.5 | 1.1 / 1.7 | 3.5 |
| CPU: animation | 7.0 / 8.4 | 6.8 / 8.7 | 1.0 |
| CPU: transforms and render-world sync | 2.0 / 2.3 | 2.0 / 2.5 | 1.0 |
| CPU: preparation and recording | 12.0 / 13.1 | 12.7 / 14.8 | 1.5 |
| CPU: whole frame | 22.1 / 24.6 | 22.8 / 26.8 | 8.0 |

The slowest 1% of frames start at 80.7 ms (high) and 69.9 ms (close), against 20. The scene uses 2.80 GiB of graphics memory and 45,001 draws. The close view is hardly cheaper: every unit is posed and casts shadows whether or not it is seen, which is what CR2 to CR4 change.

## 6. CR2: LODs (built 2026-12-25)

**The gate passes:** with the frozen 5,000, depth, scene and shadows are inside their rows in both views. The close view has little room left (5.0 to 5.4 ms of 5.5 on slow frames).

### What a LOD is

Agreed with the owner on 2026-12-25 ("Yes, add it"), and the meaning of the word everywhere in Raven:

1. **Names.** LOD0 is the full mesh. LOD1 to LOD4 are simpler versions of it, each simpler than the one before.
2. **Promise.** A LOD is used only where its difference from LOD0 is small enough on screen: 1.5 pixels at high quality.
3. **Choice.** The GPU chooses for each object, separately for the camera, each shadow and GI.
4. **Source.** The engine makes LODs by itself. When a model has artist-made ones, those are used instead.
5. **Scope.** The word means mesh detail only. How often a far unit is posed, or whether it shares a pose, is *animation LOD* and belongs to CR3's tiers.

A LOD changes at once, without a fade (the owner's yes covers this for now); moving units are judged with CR3.

### What was built

The technical choices here are delegated ones.

- **LODs at import.** `Private/Assets/MeshLods` makes up to four, for every mesh of 200 triangles or more, each a half to a third of the one before, down to about 100. It uses meshoptimizer 1.3 (MIT, download approved by the owner 2026-12-25), vendored unmodified; only `MeshLods.cpp` calls it, and its settings are in `cmake/RavenMeshoptimizer.cmake`.
- **Artist-made LODs** (`Private/Assets/ModelLods`), from FBX and glTF: a node named like the full mesh's with `_LOD1` to `_LOD4` at the end. A mesh with any of them gets none from the engine. The rules for artists are in [AssetSystem.md](AssetSystem.md#lods-and-merged-parts-2026-12-25).
- **The difference of an artist-made LOD is measured** (`Private/Assets/SurfaceDistance`): how far 95% of either surface stays from the other, the larger of the two ways. The full mesh's hidden parts do not count on a character. The share is 95%, not all, because one missing buckle would otherwise hold a whole LOD back; at 95% the engine's own LODs measure nearly what their simplifier reports.
- **A setting per model** can turn LODs off or say at which size on screen each one starts. It is a line in the model's sidecar, and an open scene follows an edit.
- **Shared vertices.** Every LOD the engine makes uses the mesh's own vertices; artist-made ones bring theirs into the same buffer. They are ordered simplest LOD first. A LOD is therefore the first N vertices, so CR3 can skin only those.
- **Colours are protected.** Texture coordinates weigh most in the simplifier. These models colour their parts from one small palette image, and with a light weight orange smeared over the steel.
- **Hidden parts are left out of a character's LODs** (`Private/Assets/VisibleSurface`). Triangles nobody outside can see are dropped before simplifying: otherwise the hair came through the helmet. It also saves about a quarter of each LOD's triangles. The full mesh keeps everything, and so do meshes without a skeleton, since a building is seen from inside too.
- **Merged parts.** Parts that share a material become one mesh. A model with one material is drawn merged through its own ID; a glTF file with several gets one part a material, `#material/<n>` ([AssetSystem.md](AssetSystem.md#lods-and-merged-parts-2026-12-25)).
- **The LOD is picked on the GPU,** per object and per view, in `Cull.comp.hlsl`: the simplest one whose difference is too small to see at that distance. Each LOD has its own indirect command.
- **A debug view, "LODs"** (last in F7's order), colours each object by the LOD the camera uses: white LOD0, green 1, blue 2, orange 3, red 4, dark grey for a mesh without any.

| View | A LOD may stray by |
| --- | --- |
| Camera | 1.5 pixels at high, 2 at medium, 3 at low |
| Sun and local shadows | 2.5 shadow texels |
| GI voxel copy | a quarter of a voxel |

`--lod-error <pixels>` replaces the camera's value; 0 draws every mesh in full in every view.

**Why 1.5 pixels at high:** 1 pixel looks closer to the full mesh, but the close view then takes 6.4 to 7.1 ms on slow frames, over its 5.5.

### The Knight's LODs and two others

Switch distances are for a 900-pixel-high view, a 60° camera and high quality; at 1440 pixels they are 1.6 times as far.

| Model | LOD0 | LOD1 | LOD2 | LOD3 | LOD4 |
| --- | --- | --- | --- | --- | --- |
| Knight | 5,800 | 1,557 from 15 m | 564 from 37 m | 203 from 77 m | 99 from 109 m |
| Mannequin | 6,916 | 1,948 from 11 m | 674 from 30 m | 230 from 69 m | 100 from 100 m |
| Flight helmet | 94,722 | 31,574 from 3 m | 10,523 from 6 m | 3,482 from 12 m | 1,156 from 24 m |

### Results

The laptop, Release, 2560 × 1440, high, GI on, Fifo. Milliseconds, typical / slow (the slowest 5% start here). Frozen: 10 s for the high view, two runs of 8 s for the close one. Walking: 12 s each.

| Row | Frozen, high | Frozen, close | Walking, high | Walking, close | Budget (slow) |
| --- | --- | --- | --- | --- | --- |
| Depth and scene | 3.2 / 4.1 | 4.5 / 5.0–5.4 | 3.2 / 4.2 | 4.5 / **5.6** | 5.5 |
| Sun shadows | 0.6 / 1.3 | 0.8 / 1.3 | 0.7 / 1.2 | 1.0 / 1.6 | 2.0 |
| GI voxel copy | 0 | 0 | 0.7 / **1.2** | 0.6 / **1.1** | 0.5 |
| GI probes and reflections | 1.3 / 2.0 | 1.5 / 2.0–**2.2** | 1.3 / **2.1** | 1.3 / 2.0 | 2.0 |
| GPU: everything else | 1.2 / 2.0 | 1.3 / 1.7–1.8 | 1.4 / **2.1** | 1.5 / **2.1** | 2.0 |
| Skinning | 0 | 0 | 14.7 / **18.7** | 14.7 / **18.9** | 0.8 |
| Whole GPU frame | 6.7 / 8.1 | 8.2–8.5 / 8.9–9.4 | 22.3 / **27.1** | 23.8 / **29.0** | 14.0 |
| CPU: animation | 0 | 0 | 4.4 / **5.2** | 4.4 / **5.5** | 1.0 |
| CPU: preparation and recording | 0.2 / 0.3 | 0.3 / 0.4 | 4.9 / **5.6** | 4.7 / **5.6** | 1.5 |
| Frame rate | 125 | 111–115 | **44** | **41** | 60 |

Bold misses its row. Before CR2 the walking scene ran at 15 and 19 FPS.

- **What is left is CR3's and CR4's.** Skinning, animation and preparation still pay for every unit separately (25,001 draws, 2.76 GiB); the voxel copy is CR4's.
- **Watch the close view.** While walking it is 0.1 ms over on depth and scene. CR3 must not add to that row.
- **Other scenes.** Against the build before CR2, one run each, typical GPU frame: Hall 5.69 to 6.01 ms, Overlook 5.09 to 4.87 ms; an earlier pair gave 5.39 to 5.43 and 4.82 to 4.79. That is no clear change either way.
- **50,000 meshes** (the lit field, one in five moving, mailbox, two runs each, alternating): the typical GPU frame fell from 8.2–9.0 to 5.9 ms, since its spheres now have LODs. CPU preparation on slow frames rose from 2.4–2.5 to 2.7–2.8 ms, inside its 3.5; the cause was not looked for.
- **Import time.** The Knight takes 39 ms more on top of 15 ms of decoding, the mannequin 34 on 21, Sponza about 435 on 805. It is spent on loader workers at every load, players' machines included. Storing the LODs on disk needs the content cook that M7 postponed; this is a reason to look at it again.

### The artist-made LODs, checked

No content has artist-made LODs yet, so the Knight's own ones were written into a copy of its glTF file as nodes named `_LOD1` to `_LOD4`, laid out beside the full mesh.

| | Triangles | Measured difference |
| --- | --- | --- |
| Made by the engine | 1,557 / 564 / 203 / 100 | 2.5 / 6.4 / 13.6 / 17.2 cm |
| Read from the file | 1,557 / 564 / 203 / 117 | 2.4 / 6.3 / 14.9 / 21.9 cm |

- **They behave alike.** Side by side at twelve distances the two Knights switch at nearly the same places (`cr2-5` in `out/suggestions/crowds/`). LOD4 has 117 triangles because one arm lacks a LOD4 there and keeps its LOD3.
- **The parts stay nine:** no `_LOD<n>` node is listed as one.
- **The setting** followed edits in a running scene: off, own sizes, a wrong line (reported, the last good one kept) and back (`cr2-7`). A packaged player's content carries it.
- **Cost of measuring:** the Knight with artist-made LODs loads in 70 ms of LOD work against 39 when the engine makes them.
- **Battle again, with all of this in:** nothing got slower. Frozen, 8 s a run: depth and scene 3.0 / 3.3 ms in the high view and 3.8 / 4.2 in the close one. Walking, 10 s: 2.9 / 3.5 and 4.1 / 4.2, at 46 FPS in both views. The lower values than in the table above are other runs on another occasion, not a gain.
- `Tests/MeshLodTests.cpp` guards the names, both formats and the setting.

### Not done

- **An artist-made LOD of a character costs skinning.** Its vertices are its own, so every pose computes them too. CR3 ends that: it skins only the LOD in use.
- **A third character.** The repository has two with enough triangles, so the flight helmet stood in.
- **LOD4 looks different when enlarged.** It loses the arms and thins the legs, from about 100 m (160 m at 1440), where a Knight is 14 to 20 pixels tall. In the high view, far ranks look a little darker and thinner than with full meshes, and a line shows where a LOD changes. The owner accepted this on 2026-12-25 from the pictures in `out/suggestions/crowds/` (`cr2-1` to `cr2-4`).
- **Moving units were not compared for popping** where a LOD changes; the pictures are still ones. CR3's look check covers it.

## 7. CR3: shared poses (built 2026-12-25)

Built in two parts: a rough crowd for the look check, which the owner accepted on 2026-12-25, then the rest. The technical choices are delegated ones.

### How a unit is posed

| Tier | Who | Pose |
| --- | --- | --- |
| Hero | Those the game marks, then those at least 250 pixels tall, tallest first, until there are 150 | Its own, every frame, with blends between clips |
| Crowd | Everyone else | The one its clip has at the last sixtieth of a second, shared; clips change with a cut |
| Crowd, small | Under 80 pixels | As crowd, 30 poses a second |
| Far | Under 20 pixels | As crowd, 15 poses a second |

- **Size on screen** comes from the box the skeleton rests in and the camera the last frame was drawn from. A unit behind the camera counts by its distance, since its shadow may be in view.
- `--hero-pixels <pixels>` moves the hero line for a run; 0 gives every unit its own pose, for comparing.
- The game sees one unit in every tier. It marks a hero with `AnimatorComponent::Hero`; marked ones always get a pose of their own, also beyond 150.

### How a shared pose is kept

- **`PoseStore`** (`Private/Animation/Animators`) samples a clip's pose the first time it is shown and keeps it until its clip has gone unused for 600 frames. A crowd in full swing samples almost nothing.
- **`SkinnedMeshes`** keeps one *shared skin* per mesh and pose, at a fixed place in `SkinFrame::Shared`. It holds only the first vertices, down to the finest LOD its nearest unit needs; a nearer unit makes it anew.
- **`VulkanSkinning`** skins it once and keeps it.
- **Compact vertices.** A skinned vertex is 20 bytes in place of 60 (`Shaders/SkinnedVertex.hlsli`): the position in full, the normal and the tangent as two packed directions. The vertex programs read it from a pool of its own; indices, texture coordinates and colors stay with the stored mesh and are never copied. Heroes use the same path.
- **One set of draws per mesh.** Groups that differ only in their pose share their indirect draws, so the number of draws follows the unit types and LODs, not the poses.
- **The limit** is eight million vertices (160 MB). Beyond it, skins unused longest go. When the ones *in use* pass it, the crowd's poses come at half the rate (from 60 down to 3.75 a second) until they fit, and return to the full rate once they have taken under a third of it for 120 frames. No unit loses its pose. If even the lowest rate does not fit, a warning says so once and the memory grows.
- **Threads.** Finding what each unit plays, its size on screen and its skin runs on the shared workers and only reads; a worker keeps its last answer, since a crowd's neighbours wear the same model; new skins are added on the frame thread afterwards. A second process has nothing to do here: the work is short and shares the scene.

### The points of section 3

1. **Motion vectors: settled.** The previous object record names the group the unit left. Its skin is still kept, so the vertex program reads the same vertex there. Where that skin lacks the vertex, or it was another mesh's, the unit's own movement counts. A shared skin's group therefore stays while the skin does, without units too.
2. **30 poses a second: accepted** by the owner at the look check. *(CR4: 60 for units of 80 pixels or more, after the owner saw shadows jitter; section 8.)*
3. **Memory: settled** by the compact vertices and the limit above.
4. **Draws: settled.** 6 for 5,000 Knights on twelve clips, against 25,001 before CR3 and about 2,000 in the rough crowd.
5. **Units changing entries: no problem at this size.** Moving a unit rewrites one record; transforms and sync take 0.5 ms on slow frames. The per-unit pose word is not needed.

### The Battle scene now

Each unit plays clips in a random order of its own: walks, runs and idles for one to five seconds, with hits, throws and pick-ups between them (`Games/Samples/Source/BattleUnits.cpp`). A third camera, `middle`, is for looking at the crowd where it is largest on screen; the benchmark measures it only when asked (`--view middle`).

### Results: the gate passes

The laptop, Release, 2560 × 1440, high, GI on, Fifo, one run of 10 s a view. Milliseconds, typical / slow (the slowest 5% start here). "Before" is CR2's walking run, where every unit played one clip. "Eight types" is the same battle with the Knight copied to eight models, each with its own mesh, textures, skeleton and poses.

| Row | High, before | High | High, eight types | Close, before | Close | Close, eight types | Budget (slow) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Skinning | 14.5 / 15.5 | 0 / 0 | 0 / 0.01 | 12.6 / 15.0 | 0.06 / 0.07 | 0.12 / 0.14 | 0.8 |
| Depth and scene | 2.9 / 3.5 | 3.1 / 3.8 | 3.1 / 3.7 | 4.1 / 4.2 | 4.4 / 4.8 | 4.4 / 4.9 | 5.5 |
| Sun shadows | 0.7 / 0.9 | 0.6 / 1.0 | 0.5 / 0.9 | 1.0 / 1.0 | 0.8 / 1.3 | 1.2 / 1.3 | 2.0 |
| GI voxel copy | 0.7 / 0.8 | 0.4 / **0.8** | 0.4 / **0.7** | 0.6 / 0.6 | 0.5 / **0.9** | 0.4 / **0.9** | 0.5 |
| Probes and reflections | – | 1.5 / 1.8 | 1.5 / 2.0 | – | 1.2 / 1.6 | 1.3 / 1.8 | 2.0 |
| Whole GPU frame | 21.4 / 23.1 | 7.0 / 8.0 | 6.9 / 7.6 | 20.9 / 23.4 | 8.5 / 9.1 | 8.8 / 9.4 | 14.0 |
| CPU: animation | 4.1 / 5.1 | 0.53 / 0.69 | 0.69 / 0.82 | 4.2 / 5.1 | 0.58 / 0.79 | 0.76 / 0.98 | 1.0 |
| CPU: transforms and render-world sync | 0.4 / 0.6 | 0.3 / 0.5 | 0.4 / 0.6 | – | 0.3 / 0.5 | 0.3 / 0.5 | 1.0 |
| CPU: preparation and recording | 4.3 / 5.4 | 0.4 / 0.7 | 0.5 / 0.8 | 4.7 / 5.3 | 0.6 / 0.8 | 0.6 / 0.8 | 1.5 |
| CPU: whole frame | 9.4 / 11.5 | 1.5 / 2.1 | 1.7 / 2.4 | 10.0 / 11.4 | 1.7 / 2.3 | 2.0 / 2.5 | 8.0 |
| Graphics memory, all of the engine | 2.76 GiB | 0.54 GiB | 0.68 GiB | – | 0.60 GiB | 0.84 GiB | – |
| Draws | 25,001 | 6 | 41 | 25,001 | 6 | 41 | – |
| Frame rate | 46 | 122 | 123 | 46 | 112 | 108 | 60 |

Bold misses its row; the voxel copy is CR4's.

- **Memory:** the close scene without its units takes 0.51 GiB, so the units add 0.09 GiB with one type and 0.33 GiB with eight, against 0.5 GB.
- **Eight types leave animation little room** in the close view (0.98 of 1.0 ms on slow frames). More units or types at once need this looked at again (CR9).
- **Checked by hand, without a tracked test:** a limit of 400,000 vertices, where the poses slowed down until they fitted; and 40 marked heroes, which kept poses of their own. A CPU test cannot load a skeleton without the asset store.

For the look check, two films of the `middle` view at 1920 × 1080 are in `out/suggestions/crowds/`: `cr3-1-shared-poses.mp4`, where every unit in sight is a crowd unit, and `cr3-2-own-poses.mp4`, the same battle with a pose for each.

## 8. CR4: shadows and GI for a crowd (built 2026-12-25)

The technical choices are delegated ones. Keeping the crowd out of GI is owner decision 3. That decision kept units near the camera in; the look round below takes them out too, which the owner accepted the same day.

### What was built

- **Animated units stay out of GI's voxel copy.** They receive bounced light, but do not block it, colour it or show in glossy reflections. Heroes stayed in at first; the look round below says why they no longer do.
- **A setting per mesh, `StaticMeshComponent::Bounce`:** Auto follows the rule above, On always keeps a mesh in, Off always leaves it out. Scene files without it read as Auto.
- **What a unit carries follows it.** A mesh without a skin on an animated unit, such as a shield, is out too. Otherwise 5,000 moving shields would bring the cost back.
- **Moving units no longer count as changes** (`VulkanGpuScene::PlanChanges`). They were more than the 4,096 changes a frame can list, so every level of the copy was filled again all the time.
- **Too small to cast.** `Cull.comp.hlsl` leaves a mesh out of a shadow map when its box is under three of the map's texels there, corner to corner (`SmallestCasterTexels`). It holds for the sun's cascades and for local lights. `--lod-error 0` turns it off with the LODs.
- **Threads and processes:** the unit's mark is one bit in its record, and both tests run in the culling pass that runs anyway. There is nothing to move to a worker or a process.

### Results before the look round

With heroes still in GI's copy. The Battle scene as in section 7, both cases measured one after the other. Milliseconds, typical / slow.

| Row | High, crowd in GI | High | Close, crowd in GI | Close | Budget (slow) |
| --- | --- | --- | --- | --- | --- |
| GI voxel copy | 0.39 / **1.07** | 0 / 0 | 0.39 / **1.02** | 0.05 / 0.45 | 0.5 |
| CPU: preparation and recording | 0.49 / 0.74 | 0.28 / 0.36 | 0.81 / 0.96 | 0.39 / 0.51 | 1.5 |
| CPU: whole frame | 1.6 / 2.2 | 1.4 / 1.8 | 2.2 / 2.6 | 1.7 / 2.2 | 8.0 |

- **The voxel copy is inside its row** in all four runs of each view: 0 ms from the high view, 0.44 to 0.47 ms close, where the heroes move in it.
- **The stage 1 exit, every GPU row inside, is not met reliably.** The laptop's GPU slows down as it warms up and reaches its power limit. All four runs had rows over:

  | Run | High view, slow frames | Close view, slow frames |
  | --- | --- | --- |
  | The first three (clock noted in the third: 1,095 to 1,455 MHz) | Probes and reflections 2.2 to 2.3, everything else 2.1 to 2.2 | Depth and scene 5.8 to 6.2, probes and reflections 2.0 to 2.1, everything else 2.0 to 2.1 |
  | The last (1,326 MHz on average) | Every row inside | Depth and scene 5.9, probes and reflections 2.2, everything else 2.1 |

  The whole GPU frame stayed at 11 ms or less of 14, and the frame rate at 102 to 105 FPS close and 114 to 124 high.
- **CR4 did not cause it.** CR3's build and this one, run in turn in the close view, cost the same in every other row at like clocks. At about 1,500 MHz every row of this one was inside: depth and scene 4.6, probes and reflections 1.9, everything else 1.7. At about 1,300 MHz they were 5.2, 2.02 and 2.02. Section 7's numbers were read without noting the clock; later measurements should note it.
- **The shadow rule changes nothing to be seen in Overlook or the 50k field,** compared with and without it. By their size, the Battle scene's units never fall under it. With the field's objects a quarter of their size, shadows take 0.12 ms instead of 0.40 (typical), and only faint shadows of distant objects a few pixels tall are gone. Frame times of Overlook, Hall and the plain 50k field were not measured again.
- **The voxel view** shows the heroes near the camera and none of the crowd, also when units carry plain meshes. Validation reported nothing.

### The first comparison for the owner

In `out/suggestions/crowds/`, the crowd in GI above and CR4, with heroes still in GI, below: `cr4-1-close.png`, `cr4-2-middle.png`, `cr4-3-high.png`.

- Deep between the units it is lighter. With the crowd in GI those places are almost black.
- The high view loses a dark blotch where the copy's finest levels held the crowd.
- Lost: units in the crowd no longer tint each other or the ground.
- If the owner sees a problem, box stand-ins are the next thing to try (owner decision 3).

### The look round (2026-12-25)

The owner did not accept the look: "Shadow jittering is still problem. Maybe... the GI is not working properly". Both were true. They were found with a diagnostic build, since removed, that plays exactly 1/60 s a frame and can move the camera evenly, so every frame can be compared.

| What was seen | Cause | Fix |
| --- | --- | --- |
| Dark, hard-edged shapes on the ground that jump as Knights near the camera walk, and black gaps between them | A Knight is about as wide as GI's probes are far apart. In the voxel copy it covered probes and switched them off (G8), and the ground between them took the light of the few left, up to a straight cell edge | Meshes of animated units, heroes too, stay out of the copy (`RenderWorldSync::BounceFlag`). `Bounce` On still puts one in |
| Every shadow edge jitters while the camera moves among units | The cascades followed the nearest and farthest depth of single frames (`ShadowFit`). A unit passing the camera or a gap to the horizon moved that by many steps, and each step gives all shadows other texels | The cascades follow everything drawn in the last 2 to 4 seconds (`ShadowFitHold`): they widen at once and narrow late. A cut starts afresh |
| Units and their shadows move in steps | Shared poses came 30 times a second, every other frame at 60 FPS | 60 a second for units of at least 80 pixels, 30 below, 15 below 20 as before |

**Measured,** the same frames before and after:

| | Before | After |
| --- | --- | --- |
| Changes of the cascades' size in a 7 s move at 2 m/s in the close view | 165 | 1 |
| Jerk of the middle view: the mean change of a pixel's change from frame to frame, of 255 (1.23 with a pose for every unit) | 1.59 | 1.27 |
| Open ground beside the Knights, bounced light only: mean change per captured frame, of 255 | 0.34 | 0.05 |

- **Not a GI fault:** the dark rectangles on the Physics scene's floor are its texture; they are there with GI off.
- **Cost.** In a pair of runs at about 1,600 MHz the close view's GPU frame is 6.65 ms (6.63 before, typical). Reflections cost 0.1 ms more, since rays go past the units; the voxel copy costs nothing. The close view with one type takes 0.68 GiB of graphics memory (0.60 before); the other cases are as in section 7.
- **CPU: animation** on slow frames is 0.7 ms from above and 0.9 close with one type, 0.9 and **1.2** with eight (budget 1.0). At 60 poses a second for every unit, eight types took 1.5 ms from above, which is why small units keep 30.
- **The stage 1 exit is still open,** as above: at about 1,300 MHz, probes and reflections, everything else and, close, depth and scene go over their rows.
- **Lost:** units near the camera no longer darken or tint the ground through GI, or show in glossy floors. Ambient occlusion and the sun's shadow still ground them.
- **Limits.** A rigid object that moves and is about a metre wide can still switch probes off as it passes; the Physics scene's showed no jump. `Bounce` Off is the way out. The cascades still change size when a view opens up, once. Above 60 FPS, crowd poses still hold for two frames or more.

`out/suggestions/crowds/cr4-4-jitter-before-after.mp4` shows five seconds of the close view while the camera moves, before above and after below.
