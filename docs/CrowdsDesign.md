# Crowds: design note

Status: **CR0 to CR2 built, 2026-12-25; the owner accepted the look of CR2's LODs the same day ("looks good to me").** The owner approved the direction and the start ("great, start the process"). Decisions 1 to 5 and 8, the frame budget and the exit are in [ROADMAP.md, Crowds](../ROADMAP.md#crowds) and are not repeated here. The assistant builds it (owner, 2026-12-25: "next pieces will be built by you"). Still missing from CR0: a specialist's answers to the [problem statement](https://claude.ai/artifact/SWphqaB3GCjbdXgsQyVpQ6), if the owner gets them.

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
