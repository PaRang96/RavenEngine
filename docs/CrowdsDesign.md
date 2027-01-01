# Crowds: design note

Status: **CR0 to CR2 built, 2026-12-25; the owner accepted the look of CR2's LODs the same day ("looks good to me"). CR3 built the same day, gate passed; the owner accepted the look of its shared-pose crowd ("Looks good, go on"; section 7). CR4 built the same day; the owner saw shadow jitter and doubted GI; three causes were fixed, and the owner accepted the look the same day. Its exit stays open (section 8). CR5 to CR8 built and CR9 measured, 2026-12-26 (sections 9 to 12); occlusion culling built 2026-12-29, bringing the close view inside (section 21); pending the owner's joint review.** The owner approved the direction and the start ("great, start the process"). Decisions 1 to 5 and 8, the frame budget and the exit are in [ROADMAP.md, Crowds](../ROADMAP.md#crowds) and are not repeated here. The assistant builds it (owner, 2026-12-25: "next pieces will be built by you"). Still missing from CR0: a specialist's answers to the [problem statement](https://claude.ai/artifact/SWphqaB3GCjbdXgsQyVpQ6), if the owner gets them.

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
| Choosing a LOD | On the GPU, in `Cull.hlsli` (both culling programs), per view by size on screen. Shadow views pick a simpler one |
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
| 6 | **An attack clip and a weapon.** The Knight's 26 clips have walks, runs, hits, deaths and a throw, but no melee attack, and the model holds no weapon. A download needs the owner's yes. *(2026-12-26: not downloaded; the units play `Throw` for a blow, section 11. 2026-12-28: settled with the Characters packs; every unit holds a sword and a shield and swings `Melee_1H_Attack_Slice_Diagonal`, section 14.)* | Before CR7 |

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
- **A frozen run is refused** when the camera moved. A key or a mouse drag that reaches the window does that, and it happened in the first try. Units that fight change what is in view by themselves, so there the run only checks that the high view began with every unit in it.
- **Unnamed passes count.** A new render pass lands in the last GPU row, and a renamed one stops the run.
- **Since CR8 the units fight** (section 11). `--repeat-check <ticks>` fights twice and compares every tick instead of measuring; `--wide` has 10,000 units.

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
- **The LOD is picked on the GPU,** per object and per view, in `Cull.hlsli`, which both culling programs share: the simplest one whose difference is too small to see at that distance. Each LOD has its own indirect command.
- **A debug view, "LODs"**, colours each object by the LOD the camera uses: white LOD0, green 1, blue 2, orange 3, red 4, dark grey for a mesh without any.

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

### The Battle scene in CR3

Since CR8 the units fight instead (section 11). Each unit plays clips in a random order of its own: walks, runs and idles for one to five seconds, with hits, throws and pick-ups between them (`Games/Samples/Source/BattleUnits.cpp`). A third camera, `middle`, is for looking at the crowd where it is largest on screen; the benchmark measures it only when asked (`--view middle`).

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
- **Too small to cast.** `Cull.hlsli` leaves a mesh out of a shadow map when its box is under three of the map's texels there, corner to corner (`SmallestCasterTexels`). It holds for the sun's cascades and for local lights. `--lod-error 0` turns it off with the LODs.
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
| Every shadow edge jitters while the camera moves among units | The cascades followed the nearest and farthest depth of single frames (`ShadowFit`). A unit passing the camera or a gap to the horizon moved that by many steps, and each step gives all shadows other texels | The cascades follow everything drawn in the last few seconds (`ShadowFitHold`): they widen at once and narrow late, an end only by two steps or more (close views, below). A cut starts afresh |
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

**Close views (2026-12-30, delegated).** The owner: "when we are having a upper vision, we now don't see jittering shadow but when it's close enough, i see wave or noise in the shadow". Most of it was ambient occlusion's noise on moving units ([VisualQualityDesign.md](VisualQualityDesign.md#v7--ambient-occlusion-and-height-fog-2026-12-02), the noise tile). The cascades added the rest: with the camera low and looking down, the held range's near or far end stepped back and forth by one 2^(1/4) step as Knights walked past, and every re-fit moved every shadow edge at once. A diagnostic build, since removed, logged each change of the cascades.
- `ShadowFitHold` now turns the held range into the span in metres, with the margins and steps `ComputeShadowCascades` used to apply. It widens at once, as before. It narrows an end only when the end moves in by `NarrowSteps` (2) steps or more, about 41%, and only once nothing in the last 4 to 8 seconds needed the width (`HoldSeconds` 4, from 2).
- **Measured,** the same camera moves: looking down among the Knights, 17 re-fits in about 50 seconds before, 10 with the two-step rule alone, 3 with the longer hold, all in the first 17 seconds after the camera settled. In the close view behind the ranks, 2 both before and after: a Knight walking up to the camera widens the near end, and it narrows again once that Knight has gone, now 6 seconds later instead of 2.6.
- **Cost:** after the view tightens, shadows keep the wider cascades, each texel up to about 19% larger, for 4 to 8 seconds.
- **Accepted** by the owner on 2026-12-30, after a look in the Battle: "the shadow quality now looks good for me".

**Blotches in the frozen scene's shadows (2026-12-31, delegated).** During the review's frozen run the owner saw mottled patches in the shadows on the ground between the ranks: "wait, the shadow still has problem". The sun's shadows were clean: with GI off, and in F7's without-GI view, each Knight's shadow is one solid shape. The patches were GI's light. They stood still from frame to frame and were the same in the build before GI-G steps 1–5, so those steps neither caused nor removed them. Turning reflections off made them fainter but did not remove them, so the probes' light carried most of them. Their cause: frozen units stand without skeletons, so `MeshBounce::Auto` treated them as still meshes and put all 5,000 into GI's voxel copy as blocks about 25 cm on a side (F7's voxel view). Those blocks shaded the probes, moved them (the probe states view showed them moved beside the Knights), and darkened the ground in the probes' light and in reflections. In the fighting battle animated units stay out of the copy (CR4), and its ground in shadow is even (`out/shadow-probe/blot-live`).
- `SamplesTool create-battle ... frozen` now writes its units with `MeshBounce::Off` (`SampleSceneBuilder::MergedModel` and `Mesh` pass a bounce), so the frozen scene's GI matches the battle's. The engine is unchanged.
- **Seen:** the same frozen close view before and after (`out/shadow-probe/blot`, `out/shadow-probe/blot-fixed`): the patches are gone, and the voxel copy holds the ground alone, as in the battle.
- **Measured** (`out/benchmark-battle-1q56v7xc`, frozen, 20 s a view, GPU 1,635 MHz and 66 °C after): every row inside, as in the frozen run just before (`out/benchmark-battle-3eqvev3v`). Probes and reflections read 1.03 / 1.22 ms on slow frames from above / close, against 1.01 / 1.08.
- **What it leaves:** any still mesh about a unit's size, many of them close together, still enters the copy and can leave such patches near it. That is [GlobalIlluminationDesign.md](GlobalIlluminationDesign.md#10-risks)'s small-meshes risk, which the screen-probe gather (GI-G steps 6–7) answers.

## 9. CR5 and CR6: moving a crowd (built 2026-12-26)

Built on the laptop, not on the Mac first as decision 5 says, since the assistant could not reach the Mac. How a game uses it is in [Physics.md](Physics.md#crowds).

### How a step works

`CrowdMovers` runs after Jolt's step. The components are the only state; its arrays are filled again every step.

1. **Read** every unit, in persistent-ID order, and sort everyone into a grid of 1.25 m cells, found by a hash.
2. **The wish.** With a goal: straight there when nothing is in the way (looked at every 16 steps, spread by ID), else along the group's field. Without one: `DesiredVelocity`.
3. **The others.** A unit slows before one it would run into, goes round it, and undoes 0.6 of an overlap a step. Units on their way to a goal keep to their right, so groups that meet pass in lanes. One within 2 m of its place makes way for those of its side with further to walk by more than 0.15 m, the arrival distance, and is walked into, not kept at a gap ([section 20](#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29)). Fighters never walk into anyone they stand next to; units on their way do not press into their own side either when their goal says `KeepsApart`.
4. **The ground.** The step follows `WalkGrid`; walls, tall steps and steep slopes stop it.
5. **Write** only what changed, each worker its own units.

**Paths** (`GroupPaths`): units with one goal share one field, which says how far every cell is from it on foot (fast marching, so ways run in any direction). A field grows outward by 8,192 cells a step, on the workers between two steps, and only as far as a unit needs it. The amount is fixed and not by the clock, so every run is alike.

### Results: the gates pass, one of them narrowly

`CrowdBenchmark`, laptop, Release, 19 workers, ms a step, typical / slow (the slowest 5% start here). The gate is 1.5 at 5,000.

| Units | Movement, open ground | Movement, around walls | Searches (1 in 8 units, 12 m) | Movement around walls, one thread, typical |
| --- | --- | --- | --- | --- |
| 5,000 | 0.82 / 1.26 | 0.91 / 1.35 | 0.24 / 0.34 | 1.24 |
| 10,000 | 1.23 / 1.88 | 1.58 / 2.54 | 0.38 / 0.53 | 2.44 |

- **Around walls, 5,000 units are at the gate, not well under it.** The table is one run. Slow frames were 1.1 to 1.4 ms in the first three runs and 1.6 to 1.8 in the last three; typical 0.8 to 1.1. The spacing rule (section 11) is not the reason: with and without it, alternating, two runs each, 1.56 and 1.58 against 1.65 and 1.58.
- **Workers and one thread end in exactly the same places.**
- **Two armies of 2,500 marching through each other around walls** for 90 s: 4,398 units arrive, 8 pairs overlap deeply, none leaves the ground. The rest are still on their way through the crowd at the goals.
- **The first step takes about 90 ms** for 192,000 cells, since it builds the walkable grid. It falls in a scene's first frame.
- **More workers help little at 5,000:** waking them costs about what they save. Work is handed out 512 units at a time.

### What went wrong on the way

- **Armies jammed** when they met; lanes and making way fixed it.
- **Lanes turned a battle round.** Fighters kept right too, and the front line slowly rotated. Only units on their way to a goal do it now.
- **Growing a field inside the step** cost up to 1.6 ms in the step a group was sent.

### Limits

- One height per cell: no bridges with a way beneath them.
- Static colliders that move or change make the grid and all fields start again, so doors are cheap only when they are rare.
- Dynamic bodies are not obstacles.

## 10. CR7: combat (built 2026-12-26)

- **Searches:** `FindNearestUnits` and `FindUnitsInRange` take many questions at once. The grid for them is built only when one is asked.
- **Moments in clips:** `ClipPassed(animator, seconds)` says whether a clip went past a moment in the last fixed step, and `ClipEnded` whether one that does not loop is over. The times are the unit's own, whatever tier draws it, so a shared pose changes no result. `AnimatorComponent::PreviousTime` holds what they need. Moments with names, set by designers, come with skeletal animation A4.
- **Orders** are records of the input stream (FD-47): `BattleOrderComponent`.
- **Repeatability:** the determinism check now works for a scene of megabytes a tick. It keeps the first run's snapshots up to 1 GiB and hashes for the rest. It leaves the camera looked through out of the hash, which the player flies once a frame.

**The battle repeats exactly:** 1,200 ticks (20 s), with deaths and reinforcements, twice.

The check found a real fault in the first version of the rules. Two units struck a third in one step, in the order of a view, which is not the same on every run. Rules now sort by persistent ID what changes the result.

## 11. CR8: the Battle sample (built 2026-12-26)

A measuring harness, as Arena is, not a game. Rules are game code in `Games/Samples/Source/`: `BattleUnits.cpp`, `BattleArmies.cpp` and `BattleCommand.cpp`.

- **A unit** looks for an enemy within 12 m once in 8 steps, runs to it, strikes within 1.7 m, and flinches, falls or strikes back. Its numbers are in `BattleComponent`.
- **5,000 stay alive.** When a unit falls, another sets out from behind its army in the same step and walks around the stones there, where its company was last sent. The body lies for 4 seconds.
- **Selecting and sending:** left-click a unit to select its company of 100, which gets an outline; left-click the ground to send it there. Both armies obey. Units that see an enemy on the way fight.
- **Picking a unit** takes 0.1 ms, and the first pick in a scene 4 ms.
- **The blow is a stand-in.** The Knight's clips have no melee attack and the model holds no weapon (section 3, point 6), so the units play `Throw`. *(2026-12-27: a sword, a shield and 22 melee clips came with [Characters](CharactersDesign.md#9-ch3-events-and-movement-from-the-clip-built-2026-12-27); the battle does not use them yet. 2026-12-28: it does, [section 14](#14-held-gear-for-a-crowd-2026-12-28).)*
- **Only the first ranks fight;** those behind press on. Holding a formation, flanking and fleeing are rules a game would add.

### Spacing (2026-12-26, owner: "Widen the spacing")

In the first version the Knights stood inside each other where the armies met. Two causes:

- **The settings were too narrow.** The helmet is 1.22 m wide and its visor reaches 0.77 m forward, but units kept 1.0 m between their middles. Now it is 1.3 m between any two, 1.7 m to an enemy and 1.5 m in formation (`BattleComponent::Spacing`). The field, the stones and the cameras moved out to match, the high camera 25% farther away.
- **The crowd let itself be squeezed.** A unit that went round the one ahead could walk into the next, and rank by rank those steps added up. The rule in section 9, step 3, stops it.

| Between neighbours of one side, middle to middle | Before | Now |
| --- | --- | --- |
| Typical | 0.75 m | 1.28 m |
| The closest 1% | 0.47 m | 1.24 m |

Before is after 15 s among units that see an enemy; now is after 30 s among all.

**Why `KeepsApart` is a setting of the goal.** For every unit, the rule jams armies that march through each other: 445 of 5,000 arrived in 90 s instead of 4,398. For one's own side alone it was 922. So ranks and reinforcements keep apart, and a company the player sends may squeeze out through its own side.

**Drawing between steps** (`TransformInterpolator`) looked every moving entity up in a map; with 5,000 of them that took 0.5 ms a frame. It is a dense list now, and the workers share it, as they share the animators' step.

## 12. CR9: measurements and the exit (2026-12-26)

The laptop, Release, 2560 × 1440, high, GI on, Fifo, plugged in. Milliseconds, typical / slow (the slowest 5% start here). The GPU clock was 1,260 to 1,395 MHz and 76 °C at the end; it can run at 1,635.

### The exit run: one minute of battle from each camera

After the spacing was widened (section 11).

| Row | High | Close | Budget (slow) |
| --- | --- | --- | --- |
| **Frame, slowest 5% / 1%** | 12.3 / 13.1 | 11.6 / 13.6 | 16.6 / 20 |
| GPU: skinning | 0.0 / 0.0 | 0.1 / 0.4 | 0.8 |
| GPU: depth and scene | 2.6 / 3.0 | 4.7 / 5.2 | 5.5 |
| GPU: sun shadows | 0.6 / 1.0 | 1.3 / 1.4 | 2.0 |
| GPU: GI, voxel copy | 0 | 0 | 0.5 |
| GPU: GI, probes and reflections | 1.4 / 1.7 | 1.4 / 1.9 | 2.0 |
| GPU: everything else | 1.5 / 1.95 | 1.3 / 1.7 | 2.0 |
| **GPU: whole frame** | 6.1 / 6.9 | 9.0 / 9.5 | 14.0 |
| CPU: simulation | 0.4 / 3.3 | 2.5 / **3.8** | 3.5 |
| CPU: animation | 0.5 / 0.6 | 1.0 / **1.3** | 1.0 |
| CPU: transforms and render-world sync | 1.0 / **1.2** | 1.4 / **1.7** | 1.0 |
| CPU: preparation and recording | 0.3 / 0.4 | 0.5 / 0.7 | 1.5 |
| CPU: everything else | 0.3 / 0.5 | 0.4 / 0.7 | 1.0 |
| **CPU: whole frame** | 2.8 / 5.5 | 5.3 / 7.7 | 8.0 |
| Frames a second | 133 | 106 | 60 |

Units add under 0.3 GiB of graphics memory (0.55 GiB in all from above, 0.77 close).

With the tight spacing the close view took 98 frames a second, and depth and scene (7.1), sun shadows (2.6) and the CPU's total (8.6) were over too: hundreds of units were pressed into the first metres before the camera.

| Exit | Result |
| --- | --- |
| A minute of battle, 5,000 kept alive by reinforcements | Yes |
| Slowest 5% within 16.6 ms, slowest 1% within 20 | **Yes,** in both views |
| Every row recorded | Yes. In the close view three CPU rows are over; from above, one. Both totals are inside |
| The same result twice | Yes (section 10) |
| The 50k field, Overlook and Hall show no regression | None beyond noise, one run each against CR4's build |
| LODs made with no hand work | Yes (section 6) |
| One run at 10,000 | Recorded below |

**Stage 2 exit** (one step within 3.5 ms): yes from above (3.3), no in the close view (3.8 on slow frames, 2.5 typical).

### Why the close view is over

- **The CPU rows are the same work on a slower CPU.** The same battle costs 1.2 to 2 times as much there on slow frames, also in rows that do not depend on the view. The likely reason is that the laptop shares its power between the two and the GPU takes about 100 W; the CPU's clock was not measured.

- **What would help the GPU further:** with the tight spacing, `--lod-error 4` instead of 1.5 took depth and scene from 6.8 to 3.8 ms, so its cost is triangles, many of them on units hidden behind others. Skipping hidden units on the GPU (occlusion culling) would save them at no cost to the look; it is not in this milestone's steps.

*Corrected 2026-12-27: the clock is only a small part of it; see [section 13](#13-the-cpu-rows-brought-inside-2026-12-27).*

### Eight unit types (owner decision 4)

Measured with the tight spacing. 10 s a view, at up to 1,635 MHz: 124 frames a second from above and 90 close; the slowest 5% take 10.8 and 12.3 ms. Whole frame on slow frames: GPU 7.5 and 12.2 ms, CPU 4.7 and 7.5. Animation is 0.7 and **1.6**, skinning 0.0 and 0.7. Graphics memory 0.76 and 0.86 GiB.

### 10,000 units, recorded only

Measured with the tight spacing. 12 s a view, `--wide`: twice the front.

| | High | Close |
| --- | --- | --- |
| Frames a second | 119 | 71 |
| Frame, slowest 5% / 1% | 11.7 / 15.0 | 15.0 / 15.4 |
| GPU, whole frame | 7.8 / 8.5 | 14.1 / **15.0** |
| CPU, whole frame | 5.8 / 7.3 | 9.0 / **12.5** |
| Simulation | 2.7 / 3.8 | 4.2 / 6.0 |

So 10,000 units hold 60 FPS in this short run, without room for anything else in the scene. Decision 7, the machine for 10,000, is the owner's.

### The other scenes, against CR4's build

One run each, same settings, whole frame, typical / slow.

| Scene | CPU, CR4 | CPU, now | GPU, CR4 | GPU, now |
| --- | --- | --- | --- | --- |
| 50k field | 1.73 / 1.96 | 1.74 / 1.97 | 5.99 / 6.27 | 5.17 / 6.44 |
| Overlook | 0.47 / 0.60 | 0.46 / 0.60 | 5.62 / 6.31 | 5.63 / 6.55 |
| Hall | 0.31 / 0.37 | 0.31 / 0.39 | 5.69 / 6.68 | 5.78 / 6.57 |

### Repaired on the way

`Test-Smoke3D.py` had not linked since the string tables joined `GameSession` (`5e80ed5`). The functions it needs are exported now, and it passes.

### Not checked

- macOS and Linux: nothing of CR5 to CR9 has been built there.
- A CPU trace of the close view, to confirm the clocks.

## 13. The CPU rows brought inside (2026-12-27)

CR9 left three CPU rows over their budget in the close view and one from above. All are inside now, by removing overhead: the look, the rules and the amount of work are the same.

**The cause.** Timing each step with and without the workers in the same run showed that the workers often cost more than they saved. Close view, typical / slow, ms:

| Step | One thread | Workers, before | Workers, now |
| --- | --- | --- | --- |
| Blending the moved transforms | 0.17 / 0.21 | **0.40 / 0.48** | 0.09 / 0.16 |
| World transforms | 0.36 / 0.45 | 0.31 / 0.39 | 0.18 / 0.28 |
| Render-world sync | 0.41 / 0.49 | 0.35 / 0.47 | 0.31 / 0.41 |

- **A shared flag.** Every blended unit wrote "something moved" to one variable, so the cores passed its cache line around. It is written once now.
- **Waking and waiting.** A parallel loop woke every worker itself and then waited for the last one to wake up and finish. The loop is rewritten ([JobSystemDesign.md](JobSystemDesign.md#the-parallel-loop-2026-12-27)).
- **Large pieces.** Pieces of 512 and 1,024 units left the frame waiting for one slow core. They are 128 and 256 now.
- **Repeated work.** The sync looked at every skinned unit twice, and the pose step looked up the same clip and skeleton for each unit in turn.

**The exit run again,** one minute from each camera, same settings as section 12:

| Row | High, before | High, now | Close, before | Close, now | Budget (slow) |
| --- | --- | --- | --- | --- | --- |
| CPU: simulation | 0.4 / 3.3 | 0.0 / 2.9 | 2.5 / **3.8** | 2.2 / 3.3 | 3.5 |
| CPU: animation | 0.5 / 0.6 | 0.5 / 0.6 | 1.0 / **1.3** | 0.7 / 0.9 | 1.0 |
| CPU: transforms and render-world sync | 1.0 / **1.2** | 0.5 / 0.7 | 1.4 / **1.7** | 0.6 / 0.8 | 1.0 |
| CPU: whole frame | 2.8 / 5.5 | 1.9 / 4.6 | 5.3 / 7.7 | 4.1 / 5.6 | 8.0 |
| Frame, slowest 5% / 1% | 12.3 / 13.1 | 12.7 / 13.3 | 11.6 / 13.6 | 11.4 / 13.6 | 16.6 / 20 |

- **Part of the difference is the laptop, not the code.** The old build measured the same day was already better than on the 26th (close, 20 s: simulation 3.1, animation 0.98, transforms and sync 1.4). Old and new in turn, three rounds of 12 s, close, slow frames: transforms and sync 1.4 to 1.6 against 0.8 to 0.9, animation 1.0 to 1.1 against 0.8 to 1.0, simulation 3.0 to 3.3 against 2.8 to 3.2, whole CPU frame 6.1 to 6.9 against 5.0 to 5.7.
- **The CPU's clock, measured this time:** the busiest core ran at 3.2 GHz from above and 2.7 GHz close in the exit run, and between 2.3 and 3.1 GHz over the day's close runs.
- **One GPU row is over:** depth and scene in the close view, 5.55 against 5.5 ms, with the GPU at 1,250 to 1,380 MHz and 78 °C. Nothing here touched it; it is the warm GPU's variation of section 8. Skipping hidden units on the GPU (section 12) remains the real answer.
- **Checked:** Debug and Release build without warnings; 22 of 22 CPU tests and the GPU test pass in both; the battle repeats exactly over 600 ticks; `Test-Smoke3D.py` passes. `JobSystemTests`, new, also ran clean under GCC's thread and address sanitizers, and the thread sanitizer catches a copy of the loop broken on purpose.

## 14. Held gear for a crowd (2026-12-28)

Every Battle unit now holds a sword on `handslot.r` and a shield on `handslot.l`, and swings `Melee_1H_Attack_Slice_Diagonal` for a blow: 10,000 held entities for 5,000 units. They are meshes without colliders.

**Owner decision.** Held things stay entities and models of their own, which a game can swap at any time; nothing is merged into the unit's mesh ("the assets should be standalone itself / engine should not make limitation to things", 2026-12-28). The engine makes the path fast instead.

**How it is kept cheap** (all delegated, by expandability: nothing limits what a game holds or how often it swaps it)

- **Only what changed is looked at.** `Attachments` keeps its attachments and characters between updates and looks again only at entities whose `JointAttachmentComponent` was written, that left the scene or the pool, or whose parent changed. `Scene::GetHierarchyRevision` says whether any parent changed at all; only then are the parents checked, in parallel. `Registry` names `Attachments` a friend for the pool ticks.
- **Only the chain is sampled.** Each clip keeps the samples of the joints from the root to the held ones, decoded once (`BoundClip::Frames`).
- **One clip, from kept places.** For each clip the places of the held joints in the model are kept at 120 a second, with and without the clip's ground movement (`BoundClip::HeldFrames`). A unit that plays one clip without a fade or a graph interpolates two of them; fades and graphs pose the chain exactly, as before. At the clip's own 30 a second the hand was up to 3.7 cm off during a swing, as interpolating a place cuts across the arc the hand moves on; at 120 a second the worst over 18 seconds of the close view was 0.5 mm. A joint whose matrix has a shear is posed as the chain is.
- **Drawn places without a world pass.** For the frame, `Attachments::Draw` writes the world transform of each held entity itself, as the world pass composes it (`Scene::ComposeLocal`), and `Restore` puts the step's back before the next world pass. Held entities with children are placed with their whole branch. Places are written unstamped, so the world pass never sees the drawn pose; entities with no step yet, as while editing, keep the old way.

**Tried and dropped: placing held meshes on the GPU.** Held meshes went through the skinning path as rigid one-joint skins, so the CPU wrote nothing per frame. It was slower in every stage (close view, mean ms: animation 1.93 to 2.45, extract 1.19 to 1.31, preparation 0.32 to 0.42) and was reverted.

**Where the time went** (close view, 30 s, mean ms, before the last two changes): a step spent 0.94 placing every attachment after the animators and 0.29 before physics; a frame spent 0.17 placing the drawn joints, 0.21 and 0.32 on the world passes after drawing and after restoring, 0.48 on skinned meshes and 0.70 on the render-world sync.

**Results** (laptop, Release, 2560 × 1440, high, GI on, Fifo; slow frames, ms; `out/benchmark-battle-70hjh6dj`)

| Row | No gear, close | Before, high / close | Now, high / close | Budget |
| --- | --- | --- | --- | --- |
| FPS | | 106.8 / 94.9 | 111.9 / 97.4 | 60 |
| CPU: simulation | 3.41 | 4.67 / 7.60 | **3.66 / 6.01** | 3.5 |
| CPU: animation | 0.95 | 1.26 / 2.28 | **1.14 / 2.35** | 1.0 |
| CPU: transforms and render-world sync | 0.88 | — / 2.05 | **1.16 / 2.17** | 1.0 |
| CPU: whole frame | 5.99 | 7.67 / 13.22 | 6.53 / **12.06** | 8.0 |

- **The step's placing** fell from 0.65 to 0.40 ms (high) and from 1.11 to 0.75 ms (close) on average with the kept places.
- **The drawn places** saved under 0.1 ms, not the 0.6 ms expected: the units are interpolated, so after drawing the world pass recomputes every unit, and with it what each one holds, whichever way the drawn places were written.
- **The GPU clock** was not recorded in this run (idle at 210 MHz before it). The GPU rows are not touched by this work.
- **Checked:** Debug and Release build without warnings; 23 of 23 CPU tests pass in Debug, and `AnimationGraphTests`, `HierarchyTests` and `AnimationRuntimeTests` in Release; in frames of an 18-second recording of the close view the swords and shields sit in the hands, with nothing left behind or floating.

**The CPU rows with gear.** Simulation and the two frame rows were over their budget with gear in both views, and the whole CPU frame in the close view. The owner chose to place held things on the step only when something needs them there (section 15).

## 15. Held things placed on the step only when needed (2026-12-28)

**Owner decision** (2026-12-28, "Step gear only when needed", over a higher budget for armies with gear): a held thing is placed on the fixed step only when something needs it there. Otherwise only what is drawn follows the joint, and the step spends nothing on it.

**The rule** (`JointAttachmentComponent`). The step places a held entity when:
- it has a collider, or something below it has one;
- another held entity is above or below it; or
- `PlaceOnStep` is set, for game rules that read where it is.

Any other held entity keeps the place of the last drawn frame: game code finds it, and its world transform, where that frame had them, and `JointPlaceComponent::Stepped` holds that place too. `Scene::GetWorldTransform` composes it from the character's current transform instead, so the two differ by as far as the character moved since that frame. The Battle's swords and shields have no colliders, so none of them is placed on the step; the Characters scene's swords have their blade boxes and still are, while its shields are not.

**How it is built** (delegated)
- `Attachments::FindSteps` decides per attachment, in parallel, walking the branch below without a stack. It counts per character how many it places. A character with none is not posed on the step.
- It runs again only when attachments come or go, a parent changes, or a collider is added, removed or written.
- `Draw` writes a held entity that is not placed on the step, and its world, for good: there is nothing for `Restore` to put back.
- Nested attachments are always placed on the step, so what is drawn of them keeps the order of section 14.

**Results** (laptop, Release, 2560 × 1440, high, GI on, Fifo; slow frames, ms; GPU at 1,035 to 1,395 MHz and up to 75 °C; `out/benchmark-battle-vbc1saja`)

| Row | No gear, close | Section 14, high / close | Now, high / close | Budget |
| --- | --- | --- | --- | --- |
| FPS | | 111.9 / 97.4 | 114.0 / 99.4 | 60 |
| CPU: simulation | 3.41 | 3.66 / 6.01 | 3.41 / **5.12** | 3.5 |
| CPU: animation | 0.95 | 1.14 / 2.35 | **1.07 / 1.89** | 1.0 |
| CPU: transforms and render-world sync | 0.88 | 1.16 / 2.17 | **1.15 / 1.91** | 1.0 |
| CPU: whole frame | 5.99 | 6.53 / 12.06 | 6.21 / **10.33** | 8.0 |

- **The step's animation work** fell from 0.75 to 0.45 ms on average in the close view (0.40 to 0.29 from above); what is left is the animators and following changes to the attachments.
- **The frame** gained too: with nothing to put back, `Restore` does not run, and the close view's animation and sync rows fell by 0.3 to 0.5 ms.
- **The high view's simulation** is inside its budget now. The close view's simulation and whole CPU frame, and both frame rows in both views, are still over.
- **Checked:** Debug and Release build without warnings; 23 of 23 CPU tests pass in Debug, and `AnimationGraphTests`, `HierarchyTests`, `AnimationRuntimeTests` and `SceneFileTests` in Release; the Characters scene's saved attachments load without the new field. With the collider view on, the practising pair's blade boxes follow their swords, and swords and shields stay in the hands. The Battle's repeat check was not run: no rule reads its gear.

## 16. The frame's cost of held gear (2026-12-28)

A timer on each stage of the close view (30 s, mean ms, before → after) found the frame's gear cost spread over many stages, each of which touches all 10,000 held entities. Each was made cheaper (delegated):

| Stage | Before | After | What changed |
| --- | --- | --- | --- |
| World pass before drawing | 0.39 | 0.35 | Held things placed only for drawing (`JointPlaceComponent::DrawnOnly`) are left to `Attachments::Draw`: the pass no longer recomputes them when their character moves. |
| World pass after drawing | 0.32 | 0.28 | The same. |
| Placing for drawing | 0.26 | 0.35 | It now writes those entities' worlds on every frame their character or joint moved. A crowd's poses change 30 times a second, but its units move on every frame, so the work moved here from the two passes. |
| Finding the meshes below characters | 0.30 | 0.26 | `SkinnedMeshes` reads the component pools directly (`Registry` friend), not through a lookup per component. |
| Regrouping skinned objects | 0.32 | 0.23 | Meshes a character carried in the last frame too are passed by (`CarriedOfIndex`). |
| Step: placing attachments | 0.17 | 0.07 | The step returns at once when nothing is placed on it. |

Almost every one of the 15,000 objects really moves on every frame of this battle, and the render-world sync places each one (0.34 ms).

**Results** (laptop, Release, 2560 × 1440, high, GI on, Fifo; slow frames, ms; GPU at 1,260 to 1,635 MHz and up to 73 °C; `out/benchmark-battle-jmo28xr_`)

| Row | Section 15, high / close | Now, high / close | Budget |
| --- | --- | --- | --- |
| FPS | 114.0 / 99.4 | 116.2 / 98.9 | 60 |
| CPU: simulation | 3.41 / 5.12 | 3.26 / **4.93** | 3.5 |
| CPU: animation | 1.07 / 1.89 | **1.12 / 2.08** | 1.0 |
| CPU: transforms and render-world sync | 1.15 / 1.91 | 0.96 / **1.66** | 1.0 |
| CPU: whole frame | 6.21 / 10.33 | 5.86 / **10.04** | 8.0 |

- **From above,** only animation is over, by 0.12 ms.
- **The close view** is over on all four rows. Its step is now mostly what it was without gear (physics 1.35 ms, game systems 0.69, animators 0.20 on average); the attachments' share is 0.3 ms, mostly following units as they die.
- **Checked:** Debug and Release build without warnings; 23 of 23 CPU tests pass in Debug, and the animation, hierarchy, scene-file, registry and physics tests in Release. In recordings of the close view and the Characters scene, swords and shields stay in the hands and the blade boxes follow the swords.

**The Knight's two body shapes** (owner's question, 2026-12-28). A Knight walks with one capsule (radius 0.35 m) and is hit on that capsule and on a sensor sphere on its head joint (radius 0.58 m), because its helmet is far wider than its body. In 33 seconds of the practising pair, all 19 blows touched only the helmet sphere and none the capsule; the other 9 were swings at the air by the Knight walking its round. One shape can do both jobs only if the walking capsule is as wide as the helmet. The owner chose that (2026-12-28): the Knight now walks and is hit on one capsule of radius 0.6 m reaching 2.4 m, which takes the same 19 blows ([CharactersDesign.md](CharactersDesign.md), section 10). Battle units already moved with one 0.65 m circle and have no hit shapes.

## 17. CPU and GPU balance checkpoint (2026-12-28)

The owner asked for a check of how work is split between the CPU and the GPU, now that a game can be made in the engine: engines that do most of their work on the CPU limited how far they could grow. Measured in the close view with the benchmark's settings (laptop, Release, 2560 × 1440, high, GI on, Fifo; `out/benchmark-battle-pi9ixzg3`, 99.1 FPS), with a temporary timer that recorded each stage's time on the main thread and the time the workers spent on its jobs.

**The GPU sets the frame rate.** It was 99% busy at 1,410 MHz, 9.7 ms a frame against its 14 ms budget: scene 3.1, depth 2.3, shadows 1.3, reflections 1.0, everything else 2.0. The frame interval (10.0 ms) is the GPU's time.

**The CPU is mostly idle, but its main thread waits.** The workers spent 12.4 ms on jobs per frame, about 1.2 of the 19 workers; with the main thread, about 2 of the laptop's 20 hardware threads were busy. The main thread's own path was 5.7 ms in a typical frame and 9.7 ms in a frame with a fixed step, which is what the over-budget CPU rows measure. The time is in serial code and in waiting for parallel stages, not in a lack of cores.

| Stage (per frame unless noted, mean ms) | Main thread | Workers | How it scales |
| --- | --- | --- | --- |
| Step: physics and crowd movement | 1.67 a step | 7.13 a step | 5 threads' worth; must stay on the CPU (below) |
| Step: game systems (`BattleUnits` 0.94) | 0.99 a step | 0.12 a step | one thread |
| Step: attachments and animators | 0.59 a step | 0.30 a step | mostly one thread |
| Blending units between steps, two world passes, placing held gear, putting them back | 1.28 | 3.22 | every moving object, every frame |
| Poses | 0.50 | 0.81 | shared poses, 30 or 60 a second |
| Skinned meshes | 0.59 | 1.85 | every character, every frame |
| Render-world sync | 0.78 | 2.07 | every moving object, every frame |
| Preparation and recording | 0.86 | | per draw, not per object |

**What could move to the GPU**

1. **Blending between steps and placing held things for drawing (recommended first).** Each frame the CPU blends 5,000 units between their last two steps, recomputes 15,000 world transforms, places 10,000 held things on the drawn pose, writes them all to the render world, and puts everything back: about 1.6 ms on the main thread and 4 ms of worker time, growing with every unit. The GPU already keeps each object's record and the previous frame's for motion vectors. If each record held the object's last two steps, and a held thing its parent object and its place on the joint, the GPU would blend and compose them in the pass that scatters the records, for well under 0.1 ms. The CPU would then write a unit only when a step moves it, and held gear only when its pose changes. Game code is unaffected: it reads the step's transforms, as now.
2. **Poses on the GPU** (0.5 ms). Worth less now that poses are shared. The joint places that game code, colliders and events need would still be computed on the CPU.
3. **Not to the GPU: physics and crowd movement.** Game rules read the results in the same step, and the determinism check needs the same results on every run; reading them back from the GPU would add a frame of delay, and GPU arithmetic differs between vendors. They already use 5 threads' worth of the workers.

**On the CPU side.** Game systems run on one thread: `BattleUnits` takes 0.94 ms of each step for 5,000 units. A parallel view for game systems (`View::ParallelEach` on the job system, for work where each entity writes only its own components) would let game code use the idle workers, which fits the ECS goal and every genre that has many units.

## 18. Blending on the GPU, held gear from its character, and parallel game systems (2026-12-28)

The two changes section 17 recommended, built at the owner's request ("Build both, starting with the GPU part"), and the step costs they uncovered. All technical choices here are delegated, by business alignment and expandability.

**Blending between steps on the GPU.** The CPU's world transforms now always hold the step's values; nothing is blended, written or put back on the CPU per frame.
- The render world keeps a *motion* per moving root: its world at the start and the end of the latest step (`GpuMotion`, 96 bytes), found from `TransformInterpolator`'s entries. Each object that follows one has a *placement* (`GpuObjectPlacement`, 64 bytes): the motion, its offset below the root, and flags.
- `Place.comp.hlsl` runs after the scatter and before culling. It blends each motion between its two steps (rotation by normalized lerp, scale and position by lerp; `BlendPlaces` is the CPU twin) and writes the object's rows and normal matrix. Motion vectors use the previous frame's rows, as before.
- What the CPU still needs drawn places for (the camera, the listener, local lights, decals) asks `RenderWorld::GetDrawnDelta`. Picking and game code stay on the step's places.

**Held gear placed from its character.** A held entity without children is drawn at its character's motion, times the joint the drawn pose gives, times its own transform: `Attachments::GetHeld` hands the joints to `RenderWorld::SetHeld`, which uploads them each frame (binding 14). The CPU no longer writes the drawn place of held gear or puts it back; `JointPlaceComponent::DrawnOnly` is gone. Held things with children keep the CPU path of section 14. Unlike the rigid one-joint skins section 14 dropped, this adds one matrix product per held object to a pass that already runs.

**Parallel game systems.** `SystemContext::Parallel` lends game systems the shared workers (`Raven/Core/Parallel.hpp`). `View::EachInParallel` visits a view in runs of 64 entities on several threads; the function may write the visited entity's components and read what no call writes, and collects what it finds per run, merged in run order. A throwing body is rethrown on the calling thread, so the system is suspended as before. `BattleUnits` acts for all units this way; it checks an enemy's health, which only the later blows change, instead of its state.

**What else the step spent, and the cuts** (close view, mean ms a step, from a temporary timer)

| Part | Before | After | Change |
| --- | --- | --- | --- |
| Crowd movement | 1.13 | 0.68 | 64 units a job instead of 512: crowded parts of the field no longer leave one worker last |
| `BattleUnits` | 0.89 | 0.54 | parallel view (the unit search's grid build, 0.12, stays serial) |
| Interpolator before and after the steps | 0.30 | 0.23 | entries that exist are written on the workers |
| Gear before physics, on steps where units die or arrive (1 in 3) | 0.65 slow | 0.46 slow | animators found again only when their pool changed; which gear the step places is found again only around what came or got a parent, and parents are read from the scene's nodes |

Tried and dropped: waking every sleeping worker at once (every pass got slower: the workers queue on one lock), smaller pieces for the gear and animator passes, and reusing the last step's end as the next start for motions (no change). The passes that remain slow are short parallel loops whose workers have gone to sleep: waking them takes about 20 µs each, in a chain.

**Results** (laptop, Release, 2560 × 1440, high, GI on, Fifo; slow frames, ms; GPU 1,230–1,455 MHz, 64–72 °C; `out/benchmark-battle-4cnzkl3_`)

| Row | Section 16, high / close | Now, high / close | Budget |
| --- | --- | --- | --- |
| FPS | 117.4 / 100.0 | 116.7 / 99.8 | 60 |
| CPU: simulation | 3.27 / 4.73 | **2.21 / 3.46** | 3.5 |
| CPU: animation | 1.12 / 2.02 | 1.04 / 1.91 | 1.0 |
| CPU: transforms and render-world sync | 1.25 / 1.96 | 1.35 / 2.16 | 1.0 |
| CPU: whole frame | 5.79 / 9.39 | **4.91** / 8.30 | 8.0 |
| GPU: depth and scene | 4.15 / 5.74 | 4.20 / 5.81 | 5.5 |
| GPU: whole frame | 8.21 / 10.08 | 8.51 / 10.27 | 14.0 |

- Simulation is inside its budget in both views; in the close view by 0.04 ms, and runs in a row varied from 3.21 to 3.57.
- The GPU's placing pass is part of "depth and scene" and costs no measurable time there.
- Still over: animation and transforms in both views, the whole CPU frame and depth-and-scene in the close view. Per frame in the close view (mean ms): poses 0.43, held gear for drawing 0.23, skinned meshes 0.49, world pass 0.28, render-world sync 0.85 (regrouping skins 0.25, written components 0.20, placements and motions 0.32).
- **Checked:** Release builds without warnings; 24 of 24 tests pass, the determinism check among them; in a recording at a 10 Hz step the swords and shields stay in the hands, and the units, the Physics sample's bodies and the Characters pair with the collider view move smoothly between steps.

## 19. The budget rule, the balance row and formations (2026-12-28)

**The budget rule** (owner, 2026-12-28: fixed per-row limits read oddly with many rows; "for example, 8 rows' 25% - 2 rows"). The frame (slow 5% within 16.6 ms, slow 1% within 20 ms) and the GPU and CPU whole frames must always pass. Of the rows that share a whole out, a quarter, rounded down, may be over their own budget: with eleven (six GPU, five CPU, each "everything else" included), two. The rows say where to look; the wholes say what players get. `scripts/Benchmark3D.py battle` ends each view's table with the count and the verdict, and `results.json` keeps them (`passes`, `rows_over`, `rows_over_allowed`). Replayed on section 18's run: the high view passes (two rows over); the close view misses, with three rows over (animation, transforms, depth and scene) and the whole CPU frame at 8.30.

**The balance row** (standing, from section 17; no budget). The job system adds up the time its workers spend on frame jobs (`JobSystem::GetFrameJobTime`), and the frame trace records each frame's share as `jobs_ns`. Under each view's table the benchmark prints a typical frame's split: the GPU's time and the main thread's, each as a share of the frame, the workers' time in threads' worth, and which side sets the frame rate. Every later milestone's exit reads it, so work that moves between the CPU and the GPU shows.

**Step 1 so far** (the close view's rows; measured with a temporary timer, now removed). Three cuts were tried and taken back out, none gaining anything:
- Keeping each character's walk down its model between frames. The walk was kept on 70% of frames and the gather cost the same, so the walk was not where its time goes.
- Workers spinning 2 ms before they sleep instead of 20 µs. Every stage got slower.
- Handling only the characters whose shared pose changed. About half of them change pose every frame, so at most half could be saved.

Giving each drawn unit its pose slot on the GPU, so the CPU stops moving thousands of units between draw groups each frame, was weighed and not built. A shared pose's draw group also carries its culling box and the LODs it was skinned for, so the change reaches culling, three vertex programs and the motion vectors. It would save about 0.1 to 0.2 ms, which brings no row inside, and the owner had ruled out engine windows for now, so its look could not be checked. The next cut is chosen from a breakdown of the render-world sync and the step frames, measured in the next run with windows.

**Formations** (approved plan of 2026-12-28; demo `out/suggestions/BattleFormations.html`). Built on Windows; it builds, but nothing has been run in the engine yet (the owner asked for no engine windows until the check at the end).
- **Engine:**
  - `PickHit` now comes for presses and releases of the left and right buttons, in order, with `Button`, `Released` and the pixel in the view (`ViewX`, `ViewY`).
  - `GameServices::GetPresentedView` gives the camera view and size the picks used, for selecting in a box (`WorldPointToScreen`).
  - `MatchPlaces` (`Raven/Math/PlaceMatching.hpp`) gives a group's members its new places without crossing: both are cut into rows along the facing, front first, and matched from one side to the other. Ties go by index, so every run matches alike.
  - The Interaction sample reads left presses only.
- **Companies:**
  - A unit keeps its company's shape: files across (`Wide`), a facing, and its place, rank by rank from the front and from the left file.
  - Its stance: guard by default; chase when ordered onto an enemy.
  - `Marching` until it first reaches its place.
  - The goal is the middle of the front rank (`PlaceInCompany`, `Samples/SampleComponents.hpp`).
  - The generator sets the companies up this way, 10 by 10, with the same destinations as before.
- **Orders** (`BattleCommand.cpp`):
  - A left-click on a unit selects its company; a left drag selects, in a box, every company of the army with more units inside it.
  - A right drag along the ground forms a front: the selected companies stand side by side, left to right as they stand now, sharing its width by their size, and face away from the camera.
  - A right-click on the ground sends them in their shape, side by side across their way, facing where they go. Until 2026-12-29 a left-click on the ground sent them too; now it clears the selection ([section 20](#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29)).
  - A right-click on an enemy sends them after it in the chase stance.
  - The camera looks with the middle button here, since the right one gives orders (`FreeFly.cpp`).
  - Each company's order is one record of the input stream. The order system matches its units to the new places with `MatchPlaces`, in the order of their persistent IDs.
- **Group moves:** every unit walks at the same speed, so the slowest company's speed is everyone's.
- **Fight rules** (`BattleUnits.cpp`):
  - On the march a unit fights what it meets, within the 12 m sight, as before.
  - Holding its place in the guard stance, it looks for enemies within 5 m of its place, lets go of one that draws it farther, and walks back.
  - In a company that is fighting, its two outer files on each side look 12 m from their places, onto the enemy's side.
  - The second rank strikes from 1.1 m farther away, past the man in front.
  - At its place a unit faces the company's front.
- **Keeping the shape** (`BattleFormation.cpp`, a fixed-step system between the units and the reinforcements):
  - When a unit falls, the men behind it in its file step up.
  - A file two shorter than the longest takes the longest file's rearmost man.
  - A reinforcement joins the back of the shortest file.
- **Checked without the engine:**
  - Release builds without warnings.
  - `MatchPlaces` turned a ten-man block a quarter turn with the front men in front, left to right.
  - The generated Battle scene has the places, facings and destinations intended (`RavenSceneTool dump`).
- **Not yet checked:**
  - How the fight looks and feels.
  - The drag and box in a real view.
  - The determinism check with the new rules (`--repeat-check`).
  - Their cost in the simulation row.

*2026-12-29: the determinism check and the simulation row are checked in [section 20](#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29); the look and feel, the drag and the box are checked by hand there too.*

**For the one run with windows** (all in one announced session): a timing breakdown of the close view's step frames for step 1's next cut; the Battle budget in both views; the full exit check of section 12 (a minute of fighting, `--repeat-check`, the 50k field, Overlook and Hall, `--wide`); and formations by hand, close up from several sides, in every order.

## 20. The exit check at a frame-rate cap (2026-12-28 and 29)

The run with windows that section 19 planned (owner: "approve all 4"): the breakdown of the close view, a cut, the Battle budget in both views and the full exit check of section 12. The laptop, Release, 2560 × 1440, high, GI on, Fifo, plugged in. Milliseconds, typical / slow (the slowest 5% start here).

**Why the Battle is measured at 75 frames a second** (owner, 2026-12-28: "cap at 75 fps, for now"). The laptop's CPU and GPU share one power limit. Running free, the close view draws about 93 frames a second, the GPU takes about 100 W, and the CPU's clock falls from about 140% of its base to 65–70% (Windows' processor performance counter, logged each second through a run). Every CPU row then reads the throttle, not the work: the whole CPU frame was 9.23 ms on slow frames. Capped at 75, the CPU holds 115–120% and the same frame reads 5.75. `scripts/Benchmark3D.py battle` passes `--max-fps 75` by default (`--max-fps 0` for none) and records it in `results.json`. The cap's sleep overshoots by about a millisecond ([GpuDrivenDesign.md](GpuDrivenDesign.md#m3-exit-record-2026-11-23)), so the Battle draws 69.5 frames a second, 14.3 ms a frame, which is still inside the 16.6 ms the floor asks for. A cap of exactly 60, with the frame row judged by work time, was offered as the cleaner rule; it stays open for later.

**What the close view's frame spends** (at the cap, mean / slow, from a temporary timer, now removed): world pass 0.31 / 0.46; poses 0.38; held gear for drawing 0.22; skinned meshes 0.44 (0.11 of it the serial placing of shared poses); render-world sync 0.89, of which placements 0.37 / 0.59, changed components 0.21 and regrouping skins 0.23. The job system's loops are short (185 µs on average) and the calling thread runs a quarter of their items, so the workers are not starved.

**The cut: placements found again only where something changed.** The render world checked every slot against its inputs on every frame. On 46% of Battle frames it also found every slot's moving root again: deaths and reinforcements change the hierarchy, add and remove slots, and give or take motions. Now:
- The scene keeps a journal of what was linked to or unlinked from a parent (`Scene::NoteRelinked`, the latest 65,536, numbered by a count that only grows). The render world walks only below those since its last Sync, and below what gained or lost a motion or became held or not.
- Slots added, and the slot that takes a removed slot's place, are found again by number.
- Otherwise only the slots whose transforms, joint places or sprites changed since the last Sync are checked. A change on an entity with children that is not their moving root, a journal that no longer reaches back far enough, or a frame on which `Attachments` moved joint places without a change tick (`RenderWorld::SetMovedUnstamped`, that frame and the next) falls back to the full parallel check.
- A temporary cross-check compared the result with the full check on every frame: no difference over 1,500 Battle frames and in the Characters scenes, where held things with children take the fallback every frame, as intended. About six slots a frame are found again in the Battle, and no frame falls back.

The transforms row did not move beyond run-to-run noise (1.44–1.52 on slow frames, against 1.49 before), although placements took 0.37 ms of it on average before. The row was not broken down again after the change, so where that time went is open. The change is kept because the check no longer grows with every drawn object on every frame.

**An independent review of the change** (three reviewers from different angles, each finding checked by another: seven findings, several found twice, all confirmed). Fixed:
- **Gear the step does not place, with children** (a torch with its flame, a shield made of several meshes, with no collider): `Attachments::Draw` moved its joint place each frame without a change tick, so the fast path kept its old place, and it would have stayed still against the body while the hand moved. Such gear keeps the drawn joint, so the change is now stamped as one; the frame then falls back to the full check, as before. No scene has such gear, so the cross-check could not meet it.
- **A new slot's placement is uploaded** (`RenderWorld` Add and AddSprite). Before, a static object or sprite added at a slot a moving object had used was drawn with the old one's motion, and a reinforcement could be drawn through a fallen unit's place for a frame. This came with section 18's placements.
- **An entity whose first step failed** (a recoverable error, FD-06) was never given its motion afterwards and was drawn without blending until another entity joined or left. The interpolator now counts an entry's first finished step as a change of who it follows. Also from section 18.
- `RenderWorld::Clear` keeps a pending `SetMovedUnstamped`, as it keeps `SetMotion` and `SetHeld`; the fast path reuses the kept lists of changes instead of allocating each frame (coding rule 8); `UpdatePlacements` and `UpdateMotions` are split (rule 7); the Battle camera's middle button is in `GettingStarted.md` and section 19 (rule 3).

After the fixes Release builds without warnings and its 24 tests pass, and Debug builds and its 23 CPU tests pass. The Battle has neither kind of gear nor failing steps, so its numbers below stand.

**Results**

| Row (slow frames) | Budget | High, 20 s | Close, 20 s | High, minute | Close, minute |
| --- | --- | --- | --- | --- | --- |
| **Frame, slowest 5% / 1%** | 16.6 / 20 | 15.13 / 15.57 | 15.16 / 15.51 | 15.14 / 15.48 | 15.14 / 15.42 |
| GPU: skinning | 0.8 | 0.01 | 0.15 | 0.00 | 0.16 |
| GPU: depth and scene | 5.5 | 3.26 | 5.43 | 3.30 | **5.80** |
| GPU: sun shadows | 2.0 | 0.96 | 1.15 | 1.29 | 1.26 |
| GPU: GI, voxel copy | 0.5 | 0 | 0 | 0 | 0 |
| GPU: GI, probes and reflections | 2.0 | 1.00 | 1.39 | 1.33 | 1.49 |
| GPU: everything else | 2.0 | 1.33 | 1.65 | 1.61 | 1.68 |
| **GPU: whole frame** | 14.0 | 6.74 | 9.52 | 6.76 | 10.16 |
| CPU: simulation | 3.5 | 2.53 | 2.57 | 2.64 | 3.09 |
| CPU: animation | 1.0 | **1.14** | **1.30** | **1.18** | **1.84** |
| CPU: transforms and render-world sync | 1.0 | **1.46** | **1.44** | **1.50** | **1.93** |
| CPU: preparation and recording | 1.5 | 0.52 | 0.63 | 0.53 | 0.67 |
| CPU: everything else | 1.0 | 0.06 | 0.06 | 0.08 | 0.06 |
| **CPU: whole frame** | 8.0 | 5.50 | 5.74 | 5.64 | 7.37 |
| Rows over, of 2 allowed | | 2, passes | 2, passes | 2, passes | **3, misses** |

`out/benchmark-battle-i2a5o5h2` (20 s a view) and `out/benchmark-battle-qzmu2sl_` (the minute); GPU 1,635 MHz, 72 °C after the first and 76.6 °C after the second.

**The close minute, split** (slow frames):

| Close minute | Depth and scene | Animation | Transforms | CPU whole frame |
| --- | --- | --- | --- | --- |
| First 40 s | 5.82 | 1.36 | 1.52 | 5.91 |
| Last 20 s | 5.76 | 2.11 | 2.25 | 8.22 |

- **Depth and scene is at its limit, not over it by much:** 4.7–5.0 typical and 5.4–5.8 on slow frames in every capped run, the depth pass about 1.9 and the scene pass about 3.0 of it. Which side of 5.5 a run lands on depends on where the fight stands in view. As in section 12, its cost is the triangles of units hidden behind others.
- **Animation and transforms are over in every run,** and they are the two rows the rule allows.
- **After about 40 s of the close view the laptop is hot** (76.6 °C), and every CPU part grows 30–40% with the same units in view: the whole CPU frame of the last 20 s alone would be 8.22. Over the minute it is 7.37.

**10,000 units, recorded only** (`--wide`, 12 s a view, `out/benchmark-battle-5y8r00v0`): 69.5 frames a second in both views, the frame's slowest 5% / 1% 15.15 / 15.57 from above and 15.18 / 15.55 close. Close, the GPU sets the rate (12.89 of 14.35 ms typical; depth and scene 9.81, GPU whole 15.15 on slow frames); from above, the CPU (8.01 typical, simulation 4.66 and whole 10.01 on slow frames). Graphics memory 0.59 and 0.81 GiB.

**The exit (section 12's list)**

| Exit | Result |
| --- | --- |
| A minute of battle, 5,000 kept alive by reinforcements | Yes, in both views |
| Slowest 5% within 16.6 ms, slowest 1% within 20 | **Yes,** 15.1 / 15.5 in both views |
| Every row recorded; at most a quarter over | From above, yes (2). Close, **no in the minute** (3: depth and scene 5.80); yes in the 20 s run (2) |
| The same result twice | Yes: `--repeat-check 3600`, 3,600 ticks matched (`out/benchmark-battle-lwx9s34j`); again after the give-way change below (`out/benchmark-battle-fkqs6h69`) |
| The 50k field, Overlook and Hall show no regression | Yes, see below |
| LODs made with no hand work | Yes (section 6) |
| One run at 10,000 | Recorded above |

**The other scenes** (uncapped, as before):
- **50k field, Fifo, one in five moving** (`out/benchmark-scale-tkes47xd`, three runs): CPU 2.07–2.31 / 2.44–2.77, GPU 7.90–8.18 / 8.76–9.14. Runs with the same settings read 9.2–9.4 / 9.8–10.0 GPU and 2.9–3.8 / 3.2–4.5 CPU before the Characters milestone and 8.9–9.2 / 9.5–9.8 and 3.0–4.1 / 3.3–4.7 after it ([CharactersDesign.md](CharactersDesign.md)), so nothing has regressed since. Section 12's 1.74 and 5.17 were measured with settings it does not record and are not comparable with these. With every object moving (`--animation all`, `out/benchmark-scale-x1bl93z2`): CPU 3.29–3.83 / 3.96–4.66, GPU 8.45–8.71 / 9.8–9.9.
- **Overlook** (`out/benchmark-showcase-k8j7ag6c`): CPU 0.35–0.41 / 0.48–0.58, GPU 4.76–5.19 / 4.98–5.92, against section 12's 0.46 / 0.60 and 5.63 / 6.55.
- **Hall:** CPU 0.29–0.34 / 0.43–0.45, GPU 6.18–6.20 / 7.05–7.22, against section 12's 0.31 / 0.39 and 5.78 / 6.57; the Characters milestone's runs read 6.0–6.2 / 6.9–7.0 GPU, so it is in line with them. Overlook against the same runs: 4.9–5.1 / 5.1–5.6.

**Formations in the numbers:** the battle with them repeats exactly (above), and the simulation row stays inside its 3.5 ms in both views at the cap (2.5 to 3.1 on slow frames). Their own cost was not split out.

**Changed on the way:** in the Battle the free camera looks with the middle mouse button, since the right one gives orders (`FreeFly.cpp`).

**Formations by hand** (2026-12-29; laptop, Release, a 1920 × 1080 window, high, GI on, the 75 cap; `out/handcheck-formations-3` to `-5`, driven by a scratch script that sends the window Windows' mouse and key messages and copies its picture).
- **No order could work: releases picked nothing.** Windows reported a button's release through `SetMouseButtonDown`, which carries the last cursor position but no framebuffer size, and the pick through the drawn frame refuses a frame of size zero. A click selected, since presses carry both, but every order waits for its release and was lost. Now `InputState::ReleaseMouseButton(MouseButtonPress)` gives a release its position as a press has it, and `Win32Window` sends every button-up message through it. A release on focus loss still has no position and picks nothing. macOS and Linux still report releases without one ([PlatformHandoff.md](PlatformHandoff.md), Mouse).
- **Then every order works.** A click on a unit selects its company, and one left drag took 12 companies in a box. A right-drag forms a front: straight ranks facing away from the camera, with reinforcements joining at the back. A right-click on the ground moves a company at about 1.5 m/s, keeping its width and facing the way it walks. A right-click on an enemy chases it and fights. The middle button looks.
- **Through a formed block was slow, and the rule that made it so is changed.** In run 3, a 12-company front 50 m wide stood in ranks on its right half in about 50 s, while the left half stood jammed shoulder to shoulder, facing every way, for about two minutes. A company sent out of a formed block was half inside after 31 s and mostly out after 61 s, about 0.3 m/s. Those it pushed more than 0.75 m off their places walked back and, no longer arrived, stopped making way, so they met it head on.
  - The rule now (`CrowdMovers::MindOthers`): a unit within 2 m of its place makes way for one of its side with further to walk by more than the 0.15 m arrival distance. An arrived unit makes way for any that has not arrived, as before, and one walking back makes way for one passing through.
  - No comfort gap is kept from one that makes way: it is walked into and pushed aside. Without this, a unit slowing over its last 0.6 m could stand 0.2 m off its place for good, held off by a neighbour standing within the 0.75 m it may be pushed before it walks back. `PhysicsTests`' crowd check found this.
  - Run 5: a company sent out of a formed block, through the company beside it, is out in about 20 s and in ranks by 30 s. The company it passed through is shoved aside, walks back, and stands in ranks again by 60 s, leaving a clean gap where the first stood. A reinforcement crossing that block took about 45 s; reinforcements keep apart from their own side. A 5-company front stands in ranks by 30 s.
  - In the same test, the old rule and the new one leave the 12 test units equally near their places, 0.27 m on average.
- **The look, close up:**
  - From the front, the ranks are regular and nearly all units face forward. A few inside a block face aside after being pushed. **Fixed** (2026-12-31, section 22, item 2).
  - From above, the files are straight.
  - A marching company keeps its files and faces the way it walks.
- **Seen, not changed:**
  - Places that fall on the rock the close cameras stand on leave units crowding round it. **Fixed** (2026-12-31, section 22, item 2).
  - A left-click on the ground also sent the selection (section 19). From above, a click that missed a unit by a few centimetres, or landed on a moving one, gave an order the player did not mean. **Decided** (owner, 2026-12-29, the recommendation approved): the left button only selects, and a left-click on the ground clears the selection (`BattleCommand.cpp`).
  - Reinforcements have no name, so the pick log shows an empty label. **Fixed** (2026-12-31, section 22, item 2).
- **Checked after these changes:**
  - Release builds without warnings and its 24 tests pass, Arena's determinism check among them. Debug builds and its 23 CPU tests pass.
  - The Battle repeats exactly over 3,600 ticks (`out/benchmark-battle-fkqs6h69`). Its hash, 5cc213a8133a0a02, is new because the rule changes how units walk.
  - The 20 s run passes in both views, with animation and transforms the two rows over (`out/benchmark-battle-6o8husuw`, table below). The GPU clock was not logged; it was at 64 °C just after.

| Slow 5% / 1%, ms | From above | Close |
| --- | --- | --- |
| Frame interval | 15.11 / 15.42 | 15.12 / 15.35 |
| GPU whole frame | 5.85 / 5.91 | 8.64 / 8.86 |
| Depth and scene | 2.79 / 2.81 | 4.87 / 5.02 |
| Simulation | 2.37 / 2.57 | 2.45 / 2.65 |
| Animation | 1.04 / 1.20 (over) | 1.21 / 1.32 (over) |
| Transforms and render-world sync | 1.34 / 1.46 (over) | 1.39 / 1.53 (over) |
| CPU whole frame | 5.12 / 5.50 | 5.48 / 5.84 |

**Decided** (owner, 2026-12-29: "Occlusion culling accepted"): the close view's depth and scene is to be cut by skipping units hidden behind others on the GPU (occlusion culling). This lifts the hold of [GpuDrivenDesign.md](GpuDrivenDesign.md) Q6, which waited for a measurement to miss on GPU time. The two other choices were simpler LODs for crowd units, which changes the look, and accepting the row as recorded.

**Since:** occlusion culling is built and the close minute passes ([section 21](#21-occlusion-culling-2026-12-29)). Open: the owner's joint review.

## 21. Occlusion culling (2026-12-29)

The owner chose this for the close view's depth and scene (section 20, Decided). The way it works is a technical choice, made by business alignment and expandability and recorded as delegated. Hidden units should stop costing triangles. Nothing that can be seen may be left out, not even for one frame, because the look is checked close up.

### How it works: two lists for the camera

1. **Early list.** The camera's culling in the Prepare pass keeps only what the camera drew in the previous frame (a mark per object slot, `Seen`). The depth pass draws this list as before.
2. **Depth pyramid.** A new compute pass, "Occlusion", reduces that depth to a pyramid of ten levels. Each level halves the last, and each texel keeps the farthest depth under it (reverse-Z: the smallest value). It is built in two dispatches of 16 × 16 threads, five levels each (`DepthPyramid.comp.hlsl`).
3. **Late list.** The same pass culls the camera again with its own program (`CullLate.comp.hlsl`), into a second list with its own commands (view `LateCameraView`). Every object in the frustum is tested: its box goes through the matrix the depth was drawn with (TAA jitter included). The test widens the box's rectangle on screen by one pixel and takes the finest level on which it spans at most three texels each way, reading up to nine. The object is hidden only when its nearest corner is behind the farthest depth there. A box that crosses the camera's plane counts as seen. A visible object that was not in the early list goes into the late list. The test sets every object's mark for the next frame.
4. **Late depth.** A new pass, "Late depth", draws the late list into the same depth. The scene pass then shades both lists with its equal-depth test.

Why two lists and not last frame's depth alone: a unit that comes out from behind another is found in the same frame. The pyramid is made of this frame's own depth, so a camera cut, a resized window or the first frame shows everything. A wrong mark costs only time: an object marked seen is drawn early, and one marked unseen is tested late. So slot reuse, a new world or a garbage mark never hide anything.

### What it keeps and what it changes

- **The camera only.** Shadow cascades, local lights, the outline view and GI's voxel copy cull as before, so units hidden from the camera still cast shadows. Outlines are shown through occluders by design (`OutlineVisibility::Always`).
- **Occluders.** Only what the depth pass draws: opaque meshes, not engine cut-outs or sprites. Cut-outs and sprites are tested like the rest.
- **Boxes.** The same as frustum culling: a skinned unit's posed box, a material's vertex-offset bound, and the GPU's placed rows (section 18).
- **Debug views.** Views without the depth prepass (unlit, normals, LODs, voxels) cull as before. The overdraw view now counts only the surfaces that are drawn.
- **Counts.** `visible_meshes` now counts what is drawn, both lists together. The benchmark checks still hold: the wall layout has nothing hidden, and from above every unit is seen.
- **Switch.** `--occlusion off` builds the old frame without the two passes, for A/B runs in one build (`RendererConfig::OcclusionCulling`).
- **Budget.** The Battle's "Depth and scene" row adds "Occlusion" and "Late depth", so the saving is not moved to "Everything else".
- **Rules.** It needs no Vulkan feature beyond what the renderer already uses: fixed-count commands (GpuDrivenDesign Q4) and no count buffer, so MoltenVK's path stays. The pyramid is a storage buffer, not images, so it takes no bindless elements and needs no mip levels in the render graph.
- **Hot reload.** The pyramid program is in the GPU scene's reload group with Scatter, Place and Cull, and is checked against its interface.

### Built (2026-12-29)

- **Two culling programs** share `Cull.hlsli`. `Cull.comp.hlsl` culls every view but the late list and only reads the marks; `CullLate.comp.hlsl` culls the late list and writes them. With one program for both, synchronization validation reported a write-after-write between the Prepare pass's dispatches, since it counts a program's write to a buffer against every dispatch of that program.
- **A barrier between the two Scatter dispatches** (objects, then placements) when both run. Validation found them writing the same rows without one. The gap dates from section 18's placements and is closed here.
- **The test was tightened once.** The first version read two-by-two texels of the level where the box spans at most two, and from close it left out about 3% (10,742 to about 10,400). Reading up to three by three one level finer leaves out four units in five (below). The one-pixel margin is for lines: the wireframe view lights pixels up to half a pixel away. A quarter-pixel margin was tried and dropped for that view.
- **An independent review** (the math, the synchronization and the wiring, each finding checked by a second reader) confirmed five problems, all fixed:
  - the pyramid's level size was written twice; it is now `VulkanGpuScene::PyramidLevelSize`, named by `GpuScene.hlsli`;
  - three functions had grown past the length rule and are split;
  - the draw count and the culling time left out the late list;
  - the benchmark let the two passes go missing even with occlusion on;
  - two comments were stale.
- **The benchmark's checks:** the two passes may be missing only with `--occlusion off`, and must then be. Both checks were seen to fail on a run of the wrong kind. The scale check's draw count counts two lists (9 shaded, 15 wireframe).

### Checked

- Release and Debug build without warnings. The 23 CPU tests pass in both.
- Synchronization validation is clean on the Battle's close view through every F7 view, with occlusion on and off, and on Hall with TAA and with SMAA (`out/occlusion-validate-4`).
- **The look** (laptop, Release, 2560 × 1440, high, GI on, TAA, the 75 cap):
  - Still units and a still camera (`out/occlusion-look-3`): with and without occlusion, the pixels more than 16/255 apart are 0.013% of the frame from close and 0.13% from above, which is TAA's noise. The overdraw view shows the same surfaces.
  - A fixed camera path through still units, stopping at nine places (`out/occlusion-look-6`): the frames match by eye. The differences after a move come from the camera stopping up to two pixels apart, since the keys are held for a time, not a distance.
  - The camera under the ground: the ground hides everything (158 meshes drawn against 2,653), and the frames match (`out/occlusion-look-7`).
  - The fighting battle with the camera moving through it (`out/occlusion-look-4`): no holes, and no units popping in.
- **Left-click** (section 20, Decided): from above, a click on a unit selected its company, a click on the ground cleared the selection, and a second one did nothing (`out/click-check-3`).

### Measured

The A/B: 20 s per view, Release, `--occlusion off` against the default, in the same hour (GPU 1,395 to 1,635 MHz, 74 to 80 °C; `out/benchmark-battle-uqe3mn8x` on, `out/benchmark-battle-ngtmnh5t` off).

| Typical / slow 5%, ms | Close, on | Close, off | From above, on | From above, off |
| --- | --- | --- | --- | --- |
| Meshes drawn (typical) | 2,353 | 10,360 | 15,065 | 15,089 |
| Depth pass | 1.35 / 1.60 | 1.96 / 2.23 | 1.12 / 1.27 | 1.19 / 1.30 |
| Occlusion + late depth | 0.10 / 0.14 | — | 0.09 / 0.10 | — |
| Scene pass | 2.24 / 2.60 | 3.12 / 3.51 | 2.08 / 2.32 | 2.20 / 2.39 |
| Depth and scene row | 3.70 / 4.32 | 5.08 / 5.75 (over) | 3.30 / 3.69 | 3.39 / 3.69 |
| GPU whole frame | 7.63 / 9.08 | 9.08 / 10.18 | 6.84 / 8.00 | 7.12 / 8.10 |

- From close, occlusion culling draws a quarter of the meshes and takes 1.4 ms off the row on slow frames. From above, where nothing is hidden, it costs nothing measurable.
- **The other scenes** (`out/benchmark-scale-gvenksek`, `-x57e14le`, `out/benchmark-showcase-fc7pqsxv`): the 50k wall runs at 121 to 127 FPS, against M3's 126.5. The 50k field's GPU frame is 7.56 to 7.88 ms typical, against 7.90 to 8.18 on 2026-12-28. In Overlook and Hall the occlusion pass costs 0.07 ms. Their other differences from 2026-12-28 lie within the spread between runs, with other programs using the GPU.
- **Warm, three rows over:** in all four 20 s runs, on and off alike, three rows were over: animation, transforms, and either GPU "everything else" or the depth row. The laptop was warm after the look checks, and the CPU rows read 20 to 40% above 2026-12-28's in both. So this is the machine's state, not occlusion culling. A minute run straight after, at 78 to 83 °C, read the same: three rows over in both views, so that minute misses the quarter rule (`out/benchmark-battle-970dv5ja`).

**The exit's minute again** (cooled to 62 °C first, 78 °C after; `out/benchmark-battle-qmevmams`):

| Row (slow 5%) | Budget | From above | Close | Close, section 20 |
| --- | --- | --- | --- | --- |
| **Frame, slowest 5% / 1%** | 16.6 / 20 | 15.12 / 15.37 | 15.11 / 15.29 | 15.14 / 15.42 |
| GPU: depth and scene | 5.5 | 2.91 | 3.75 | **5.80** |
| GPU: everything else | 2.0 | 1.30 | 1.41 | 1.68 |
| **GPU: whole frame** | 14.0 | 6.12 | 7.60 | 10.16 |
| CPU: simulation | 3.5 | 2.54 | 2.54 | 3.09 |
| CPU: animation | 1.0 | **1.05** | **1.24** | **1.84** |
| CPU: transforms and render-world sync | 1.0 | **1.42** | **1.46** | **1.93** |
| **CPU: whole frame** | 8.0 | 5.38 | 5.71 | 7.37 |
| Rows over, of 2 allowed | | 2, passes | 2, passes | **3, misses** |

The close minute now passes the quarter rule: depth and scene is 3.75 on slow frames, 2 ms under its budget, and the GPU's whole frame falls from 10.16 to 7.60. Animation and transforms are the two rows over, as the rule allows. Section 12's exit list is met in both views.

**10,000 units again, recorded only** (`--wide`, 12 s a view, cooled to 63 °C first, 72 °C after; `out/benchmark-battle-01_3kodw`): 69.3 and 69.5 frames a second; the frame's slowest 5% / 1% are 15.13 / 15.37 from above and 15.12 / 15.26 close. From close, depth and scene falls from section 20's 9.81 to 3.99 on slow frames, and the GPU's whole frame from 15.15 to 8.02. The CPU now sets the rate in both views: simulation is 4.40 against 3.5, and the whole CPU frame is 9.08 from above and 9.52 close, against 8.0. So the machine for 10,000 (owner decision 7) is now a question of CPU time, not GPU time.

## 22. Joint review (2026-12-31)

The owner's one review of Crowds (decision 8), item by item; the list of seven came from the records, checked against the runs on disk.

1. **The exit, accepted as built** (owner: "Accept as built"). The cooled minute of section 21 passes in both views (frame 15.1 / 15.3–15.4 ms on slow 5% / 1% frames, both whole frames inside, animation and transforms the two rows over). The warm minute (`out/benchmark-battle-970dv5ja`, 78 to 83 °C) held 69 FPS (frame 15.2 ms on slow frames), but had three rows over and the close view's CPU frame at 9.9 ms against 8.0, so it misses the quarter rule; players get the frame rate either way. Cutting animation and transforms stays open as "The CPU rows with held gear" (TODO), to be weighed with decision 7, which needs the same CPU time. Accepted with it, as the review listed them: ranks wait behind their own side (`MoverGoalComponent::KeepsApart`); the Battle's camera looks with the middle button; the crowd backend (`MoverBackend::Crowd` behind `MoverComponent`, FD-47) is the movement contract game code is written against.

2. **Formations: the three flaws section 20 saw, fixed** (owner: "fix those", with the assistant checking them while the owner was away).
   - **A rock in a company's ranks leaves a hole.** The walk grid now joins its walkable cells into patches, the steps a unit takes from cell to cell, again after each change (`WalkGrid::FindRegions`). Game code reads them through `PhysicsQueries::GetGroundRegion`: places on one patch give one number, and a rock's or a wall's top is a patch of its own. An order or the formation's upkeep opens a company's places whose ground, and the ground a unit's radius (0.65 m) round them on four sides and four corners, is the patch most places of its first 12 ranks lie on (`OpenGround`, `BattleFormation.cpp`). That fixed block makes the patch change only with the order, not as men fall, join or walk. Each file's men take its open places front to back (`FillFile`), in an order and in the upkeep alike, so the men behind a rock stand behind it and a fall moves no one needlessly. A file that passes 16 closed places in a row has left the ground at the field's edge, not met a rock: its other men stand on behind its last open place. Nothing is kept between calls. The order logs the holes, for example "Company 6 of the west army stands round 3 places where the ground cannot be walked on".
     - Why patches and not the ground near the company: the first two versions read the ground round the company and kept its largest joined part. The reviews showed that this breaks on the Battle's 4 × 14 m stones, which are wider than a narrow company's reach: one side of a stone was closed though units walk round its ends, and places past the read ground counted as open, on a stone's top. The walk grid sees the whole field, as the crowd's own paths do (decided as delegated; an RTS needs the same question for its orders).
   - **A unit pushed aside faces the front.** A unit standing still (under the 0.35 m/s walk clip) within 1 m of its place faces the company's front, as an arrived one does (`BattleUnits.cpp`). The 1 m reaches past the crowd's 0.75 m before an arrived unit walks back, so one pushed before it arrived is caught too. A unit walking in faces its way until it arrives.
   - **Every log line names an entity.** `Scene::GetLogName` gives the label, or `entity <persistent ID>` for one without, such as a reinforcement made by Commands. The pick log and the physics warnings use it, replacing four copies of the same fallback.
   - **Checked:**
     - Release and Debug build without warnings; their 23 CPU tests pass.
     - Three reviews. The first found four problems in the first version: a narrow company split by the rock kept only its rear half; holes shifted the rows `MatchPlaces` matches; the order and the upkeep filled holes differently; the face-front rule caught marching units in their last metre. The second found the stones above. The third found that a file running off the field's edge searched to the last place number and logged them all as holes, and that choosing the patch from where the men stood could change after a fall on a field split in two; a last check found the same on a near tie while the patch was counted over the company's size. A final review found the clearance round a place smaller than a unit's radius, the 16-place limit off by one, and the formation and unit systems grown past the 80-line rule without a split (coding rule 7): both are now split into named steps (`BalanceFiles`, `PlaceFiles`; `FindEnemies`, `Act`, `Move`, `LandBlows`). All are fixed in the version described here.
     - **Open: the patches' cost on a large changing map.** Joining the patches walks the whole grid after each change of the static colliders, on one thread. On the Battle that is about 258,000 cells, once at load. On a 1 km map (the grid's limit, 4 million cells) where buildings go up or walls fall during play, it would cost an estimated tens of milliseconds at each change. The fix, when such a map is built: spread the joining over steps on the workers, as the group paths are (`GroupPaths`).
     - The Battle repeats exactly over 3,600 ticks (`out/benchmark-battle-dnwzqv18`, hash edc19a0c6fc55941 in each version, the split included. It differs from section 20's 5cc213a8133a0a02: the face-front rule turns pushed units that hold their ground, and the scene hash includes rotations. No repeat run was made of the code just before this change, so other changes since 2026-12-29 are not told apart from it).
     - The 20 s run passes in both views, with animation and transforms the two rows over as before (`out/benchmark-battle-i7b_327w`, final code; GPU at 1,635 MHz, 75 to 77 °C). Slow 5% frames: frame interval 15.16 from above and 15.13 close; simulation 2.72 and 2.98 against 3.5; CPU whole frame 5.86 and 6.99 against 8.0; GPU whole frame 6.42 and 7.72.
     - By hand in the close view (`out/handcheck-formations-6` to `-12`, the last on the final code): one company sent with its front just past the rock stands round 3 empty places, 4 once the clearance is a unit's radius, with no crowd round the rock after 45 s, and no unit logs that it stands still. The reinforcement picked in run 6 logs as `entity 865d62c7408fa446`.
   - **Accepted** (owner, 2026-12-31: "Formation is just an example, it is not super important task to do", then "Go ahead with item 3"). Sample-game flaws are fixed with the smallest change from now on.
3. **GI-G steps 1–5 and the frozen scene's bounce, accepted and pushed** (owner: "Go ahead with item 3"). The robust probes ([GlobalIlluminationDesign.md, GI-G steps 1–5](GlobalIlluminationDesign.md#gi-g-steps-15--robust-probes-2026-12-29-windows)) and the frozen Battle's units left out of GI's bounce ([section 8](#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25)) were committed with items 1 and 2's work and pushed to master.
4. **The Battle is measured at a 75 FPS cap, kept** (owner, 2026-12-31: "Keep the 75 FPS cap, but this can be changed later by my decision"). The cap of section 20 stays the rule for every later exit that measures the Battle; the owner may change it. Weighed and not chosen: exactly 60, judged by work time (the cap's sleep overshoots by about a millisecond, so it would draw about 57 a second, and it leaves no margin above the floor), and no cap (the CPU rows would read the shared power limit, not the work).
5. **The machine for 10,000 is the laptop** (owner decision 7, 2026-12-31: "Keep 10,000 as a goal on this laptop"). 10,000 stays a goal, not an exit gate, on the minimum-spec laptop. The latest run (section 21) holds 69 FPS with the GPU at half its budget; the CPU sets the limit (whole CPU frame 9.1–9.5 against 8.0, simulation 4.4 against 3.5 on slow frames). The CPU work that closes it is the open row "The CPU rows with held gear" (TODO). Weighed and not chosen: a faster desktop for 10,000 (a purchase and a second machine), and leaving it open until a game needs it.
6. **LODs: three layers, in this order** (owner, 2026-12-31: "Lod, we can use multiple fbx for same mesh asset for simplicity / Think of other choices, to do things better", then "Approve the three layers in that order"). A study found that Unity, Unreal, Godot, O3DE and Bevy all make LODs once and store them; Raven alone makes them at every load (Knight 35 ms, of which 24 ms is the hidden-part search, `VisibleSurface`; Sponza about 0.44 s), and a scene's models load one after another on the main thread. Artist-made LODs cost 70 ms because they are measured; switch sizes in the sidecar skip that.
   - **Layer 1, faster LOD making:** a scene's models load in parallel, and the hidden-part search and the levels use the workers (estimated Knight 35 → about 10 ms; measured when built).
   - **Layer 2, artist LODs as separate files:** `<model>_LOD<n>` files tied to the mesh by its sidecar, as Unreal's per-level import, beside the one-file `_LOD<n>` nodes; skin indices matched to the full mesh's joints; the files are not listed as models of their own; switch sizes in the sidecar skip measuring.
   - **Layer 3, one shared store** ([FutureDecisions.md, FD-35 (c)](FutureDecisions.md#fd-35--the-derived-data-cache-and-cooking-for-players)): LODs made once and stored by content, read and written by development sessions, and copied by packaging so players never make them. It reopens M7's O5, so its own step; the store's place and size limit are decided when it starts.
   - Weighed and not chosen: cluster LODs as in Nanite (none for skinned meshes there; needs GPU features and a download), pictures of far units (baked, and outside the lighting), LODs made after load (a battle starts at full detail).
7. **What comes after the review** (owner, 2026-12-31: "Approve the order"): close this review (records committed and pushed, stale Crowds lines tidied); LOD layers 1, 2 and 3 (the store's place and size limit asked when layer 3 starts); the Characters joint review, with the owner's first look at a blended character; GI-G steps 6–7, the screen-probe gather, then GI's joint review; closing the editor foundations (M9: one quiet measurement run, the hand checks and its joint review, which places M10). Standing goals, not steps: the CPU work toward 10,000 units, and other platforms, which wait for the owner.

## 23. LOD layers 1 and 2 (2026-12-31)

Built on Windows as the joint review's item 6 ordered ([section 22](#22-joint-review-2026-12-31)); layer 3 waited for the owner's answers on the store's place and size limit (given on 2027-01-01, [section 24](#24-lod-layer-3-the-derived-data-store-2027-01-01)). Technical choices were delegated and judged by business alignment and expandability.

**Layer 1, faster LOD making.**
- `KeepVisibleTriangles` (`Private/Assets/VisibleSurface`) draws its 32 views in 8 groups, each with its own buffers made before the loop; a triangle is kept when any group saw it, so grouping cannot change the result. `MeasureLods` (`Private/Assets/MeshLods`) measures each artist LOD both ways as separate jobs and keeps the first exception. Both run on `JobSystem::ParallelFor` when given workers. The engine's own simplification stays one chain, as before, so the accepted look does not change.
- Scenes load side by side: `GameSession::LeaseAssets` starts every named asset with the new `AssetStore::Prefetch`, then uses each in turn, then does the same for the assets they bring (sound clips, graph clips, material textures). `Acquire` takes over a load no worker has started, or waits for a running one, so nothing decodes twice. A scene's loads hand their LOD work to the frame workers, since the frame waits for the scene; runtime `Request` loads keep to the background.
- Each managed asset has a stop source, asked when its last lease ends. A load of an asset no one holds any more (a scene that was rejected halfway) ends its LOD work early instead of running frame jobs whose result is thrown away.
- Measured in Release on the laptop, best of 5, 19 workers, Knight.glb's merged mesh: making the LODs takes 17.9 ms instead of 36.1; measuring them as artist LODs, 19.9 ms instead of 70.4. The output is byte-identical to the serial path (vertices, indices, LOD ranges and errors). A scene's whole load was not timed apart: the Battle has one heavy mesh, so its gain is about the Knight's, plus files overlapping.

**Layer 2, artist LODs as separate files.**
- `Knight_LOD1.fbx` beside `Knight.fbx` is its LOD1 (`LodFileLevel`): the same format (`.gltf` and `.glb` as one), the same name before `_LOD`, any case in `_LOD`, LOD1 to LOD4. The development import records it as `lod-file 1 "Knight_LOD1.fbx"` in the sidecar (`LodSettings::Files`), the scan lists no LOD file as a model (`IsLodFile`, decided by `LodFileLevel` over the folder so both always agree), the player manifest carries the lines, and packaging copies the files beside the model.
- Decoding (`AddLodFiles`, since layer 3 in `MeshImport.cpp`; `AppendLodVersion` in `ModelLods.cpp`) reads each file's same part and appends it as the next simpler LOD: its vertices after the mesh's, its skin's joints matched to the mesh's palette by name path and bind (`SameBind`), new entries added within the 256-joint limit. A merged material part is matched by its material's name, since files number materials apart. A part a file lacks keeps its more detailed versions; a model with `_LOD` nodes and LOD files, or a LOD file with LODs inside, is refused with a message naming the file. `BuildMeshLods` then measures and orders them like a node's LODs; a `lods` line with sizes skips measuring. The files and the bytes read are the asset's watched inputs, so saving one reloads the model.
- Checked with a probe on a copy of the Knight: a glb `_LOD1` shares the model's 20 joints; an FBX copy of the same Knight binds the same joints at other matrices and adds its own 20, which draws correctly at the cost of more matrices (that is why a LOD file must now be in the model's format); a `lods 0.4` line keeps its file line and skips measuring; a wrongly cased name stays a model of its own in both the scan and the import.

**Review.** A review of both layers found nine defects (ten reports, two the same), all fixed: a publish failure in `Acquire` left an asset loading forever; a rejected scene left LOD helpers on frame workers (the stop source above); the scan and the import disagreed on letter case; a `lods` line dropped earlier `lod-file` lines; merged material parts were matched by number; a part missing from a LOD file failed the whole part; the LOD files' bytes were not given to the watch; a moved comment; and four functions this step grew past 80 lines were split under coding rule 7 (`ScanContent` into `ContentScan`, `ParseSidecar`'s model lines, `StagePlayerContent`'s per-asset step, and `SceneProject::Decode`'s records, settings and scene list). The CPU and GPU tests pass in Debug (24 of 24); the GPU tests load Arena scenes through the new prefetch.

**Not checked:** a look at artist-made LOD files in a running scene (the project has none yet), and macOS and Linux, which follow through the same code.

## 24. LOD layer 3: the derived-data store (2027-01-01)

Built on Windows as the third LOD layer of the joint review's item 6 ([section 22](#22-joint-review-2026-12-31)), and FD-35 (c) for meshes ([FutureDecisions.md](FutureDecisions.md#fd-35--the-derived-data-cache-and-cooking-for-players)). The owner settled the two questions it raised on 2027-01-01, both with "Approve the recommendation": the store is a per-user cache folder, movable by a setting; and it has no size cap, removes entries unused for 30 days (adjustable), and can be cleared by a command. Technical choices were delegated and judged by business alignment and expandability.

**What it is.** A made mesh (decoded, merged with its LOD files, its LODs made and measured) is kept as an entry filed by a key, the text of everything it was made from:
- the versions of the importer (`ImporterVersion::Fbx`), the stored layout, meshoptimizer, ufbx and cgltf, and the engine's vertex sizes;
- the part, the `lods` settings, and the size and digest of the model, of each LOD file and of each glTF buffer either of them reads, named by the sidecar's or the model's own text, never by the name on disk.

Any change to any of them makes a new key. An old entry is never read again, so there is nothing to invalidate. MikkTSpace has no version mark, so swapping it bumps `ImporterVersion::Fbx`, as its update script now says. The key text is kept inside the entry and compared on every read, so two keys that hash alike cannot be confused, and a digest of the payload catches a damaged file, which is then made again.

**Where.** Development and staged runs read and write `%LOCALAPPDATA%\RavenEngine\DerivedData` (the per-user data folder on macOS and Linux), shared by every game and checkout on the machine. `RAVEN_DERIVED_DATA` moves it, and must be an absolute folder. `RAVEN_DERIVED_DATA_DAYS` changes the 30 days. A writable store removes entries unused for that long once a day, on a thread of its own; each read marks an entry used. `RavenSceneTool clear-derived-data` removes the entries, unfinished writes and the cleanup's marker, and nothing else in the folder. `stage-player` writes each mesh's entry into the package's `Content/DerivedData`, reusing this machine's entries, and a packaged player only reads it.

**Code.**
- `Private/Assets/DerivedData` holds the store: the entry format, atomic writes, the sweep and the clear.
- `Private/Assets/MeshImport` holds `ImportMesh`, the one path for development loads, reloads and packaging, together with the key and the stored mesh's format. The LOD-file code moved there from `AssetStore.cpp`.
- `ListModelBuffers` names a glTF's external buffers as cgltf finds them. A buffer is now a watched input of the model's meshes, skeleton and clips, so saving a `.bin` reloads them, and packaging copies it. Packaged `.gltf` models with a `.bin` could not load before, a defect this step found.
- `AssetStore` and `SceneProject` take `AssetServices` (the workers and the store) when they are made. `GameSession` owns the store and takes the workers in its constructor. This also fixes a gap left by layer 1: the start scene loaded before the session had its workers, so its assets were not loaded side by side.

**Measured** in Release on the laptop:
- **Knight.glb** (best of 5): made in 28–29 ms; read back in 0.9 ms by a new process. The first read of a newly written entry took about 150 ms once, which looks like the virus scanner checking a new file.
- **Packaging** Characters and Sponza (107 meshes, 17 MB of entries): 4.6 s with an empty store, 1.9 s reusing it. Both packages were identical.
- **A player's 107 meshes**, read on one thread: 2.6 s made, 1.0 s from the package. Most of what is left is reading Sponza's 9.5 MB buffer for each part's key.
- **The Sponza scene's start**, the whole process with a one-tick run: 4.2 s before this step, 2.3 s with an empty store (the workers now load the start scene), 1.4 s with the store filled. When a mesh is made, its buffers are read again to make sure no export changed them meanwhile; that costs about 0.4 s of the empty-store start, once per machine.

**Review.** A first review of the step confirmed four defects, all fixed:
- the reload watch could not read a buffer over 64 MB;
- the key and the decode read a buffer at different moments, so a re-export in between could keep a mesh under the old bytes' key;
- the key named the model's file as found on disk, whose letter case a package may not keep;
- the clear command removed everything in the folder.

It also confirmed two robustness fixes: the folder setting is now read as a path through the platform layer, so a folder name outside the system code page works; and the cleanup thread's error message can no longer end the program. Rule fixes: one shared byte reader and writer (`Core/ByteFormat.hpp`) and one unfinished-save mark (`Files::UnfinishedSaveMark`); packaging copies `ImportMesh`'s own input list; the cgltf version reaches the key from CMake; stale comments were fixed; and functions this step grew were split (`StagePlayerContent`, the tool's and the host's `main`). A second review of the fixes found two more, also fixed: the larger buffer limit reached the watched model file itself, and a buffer two files share was listed twice, which made the watch start without its baseline; it also corrected four sentences of these notes. The CPU and GPU tests pass in Debug (24 of 24), and Release builds clean.

**Not checked:** artist LOD files in a running scene (the project has none yet), the Battle scene's load time on its own, and macOS and Linux, which build the new POSIX file in CI.

**Left as it was:** the "next edit of the asset system" row in `TODO.md`'s code-quality table. It is a batch of about ten earlier findings, including a measurement of Sponza's loading and reloading, and is larger than this step. Layers 1 to 3 edited the asset system without taking it, so the owner set its time on 2027-01-01: its own step right after M9 closes ("Approve the cleanup batch after M9 closes").
