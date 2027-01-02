# Global illumination: design note

Status: **decided 2026-12-11** (owner: "Approve the suggestions", with "reflections should come together if possible"): GI-A (b), probe grids updated every frame; GI-B (ii), a voxel copy traced in compute, with (iv) as the trigger for hardware ray tracing; GI-C (b), diffuse GI **and glossy reflections** in this milestone (section 5, GI-C); GI-D (a), 2.0 / 1.0 ms / off for diffuse GI, with the reflections' own budget beside it (GI-F, 1.0 / 0.5 ms / off, confirmed the same day: "seems to be reasonable, for now"); GI-E (a), built directly, Mac first, one joint review. Written on the Mac (planning decision 21 as amended 2026-12-10); the budgets are the Windows laptop's, and section 9 holds the Mac's numbers from before GI, which the owner asked for on 2026-12-11 so that GI does not cost the Mac too much frame rate. The long-term direction, layered GI, was decided on 2026-12-29 ([GI-G](#gi-g--the-long-term-direction--decided-2026-12-29)); its steps 1–5 were built on Windows on 2026-12-29 and accepted in the Crowds joint review, and steps 6–7, the screen-probe gather, were built on Windows on 2027-01-01, the budget kept as built (decision 3).

Global illumination is the light that reaches a surface after bouncing off other surfaces: a sunlit floor brightening the ceiling above it, a red wall tinting what stands beside it, a room lit only through its door staying dark in its corners. The renderer's direction has named it since 2026-11-26 (planning decision 17, [FD-26](RenderingContentDesign.md#fd-26--lighting-in-v1)), and M8 built the path up to it ([VisualQualityDesign.md, section 10](VisualQualityDesign.md#10-after-m8-global-illumination)). The owner's order after M8 is the editor, global illumination, then skeletal animation; where this milestone sits against M10, the editor's panels, is decided at M9's joint review (ED-B).

## 1. What exists (checked 2026-12-11, `m9-f8` at `a7aa874`)

- **The frame** is a render graph of 16 passes: Prepare, Lights, Environment, Shadows, Local shadows, Depth, Ambient occlusion, Ambient occlusion blur, Scene, Exposure, Depth range, Outlines, Outline edges, Temporal, Bloom, Output. Ctrl+F7 and the frame trace time each pass.
- **Direct light:** the sun with four shadow cascades, up to 256 local lights in view with the 8 nearest shadowed (an atlas), all in physical units ([LightingGuide.md](LightingGuide.md)).
- **Indirect light today is the sky alone.** The Environment pass turns the sky (computed for the sun, or a photograph) into a diffuse map and a reflection map, and `RavenShade` reads them at every surface. The only thing that darkens them is screen-space ambient occlusion, a few decimetres around each pixel. So the sky lights a room's interior as if it stood outdoors, sky reflections shine on indoor floors, a sunlit wall lights nothing near it, and a torch's light stops at the first surface.
- **Seams kept for GI:** lighting sits behind one function in `Raven/Material.hlsli`, so GI changes it and no material shader; the per-view split (FD-25); HDR with exposure; TAA, which smooths a noisy estimate over frames; the bindless texture array; quality tiers that switch at runtime (V10).
- **GPUs.** The minimum-spec laptop's RTX 3070 Ti Laptop GPU has hardware ray tracing. The M1 Pro has none through Vulkan: today's driver (KosmicKrisp, Vulkan 1.4) offers no ray queries, no acceleration structures and no geometry shaders (`vulkaninfo`, 2026-12-11). Intel Iris Xe, a verified device, has no ray tracing hardware either.

## 2. What GI must do for the target genres

| Need | RTS | RPG | So GI must |
| --- | --- | --- | --- |
| Interiors | Few | Rooms, halls, caves, dungeons | Keep the sky out of places it cannot see, without a baking step |
| Time of day | Day and night maps | Day and night cycle | Follow the sun as it moves |
| Many lights | Spells, fires, night battles | Torches, lamps, spells | Let local lights and glowing surfaces bounce |
| Scale | Wide maps from a high camera, thousands of units | Close camera, dense props | Cover a wide area at low detail and the camera's surroundings at more |
| Moving things | Units, buildings going up and falling | Doors, characters | Receive bounce light as they move; their own bounce may lag |
| Iteration | — | — | Show a lighting or scene edit within a second, as everything else reloads (no bake to wait for) |

Glossy reflections of the room (not the sky) are wanted too, but matter less in both genres than diffuse bounce and indoor darkness; GI-C asks how far this milestone goes.

## 3. How other engines do it

- **Baked lightmaps and probes** (Unity's built-in path, Godot's LightmapGI): the best quality for still scenes, computed offline into textures and probes. No time of day, no moving lights, a second UV set for every mesh, and a bake measured in minutes after each edit.
- **Probe grids updated every frame** (DDGI, "dynamic diffuse global illumination", from NVIDIA's research and used in many games): a grid of points around the camera, each shooting a few rays per frame and keeping a small map of the light arriving from every direction and how far the nearest surface is. Surfaces blend the eight probes around them, ignoring probes behind a wall. Fully dynamic and cheap per pixel; detail finer than the probe spacing comes from ambient occlusion.
- **Voxel cone tracing** (Godot's VoxelGI, NVIDIA's VXGI): the scene drawn into a 3D texture, then cones traced through it per pixel. Diffuse and glossy, dynamic, but expensive per pixel and in memory, and it leaks through walls thinner than a voxel.
- **Distance fields with a surface cache** (Unreal's Lumen, Godot's SDFGI in a simpler form): the most complete real-time result, diffuse and glossy over wide areas, with hardware ray tracing as an option. Large: per-mesh distance fields made at import, a cache of lit surface cards, screen traces, and months of work.
- **Screen-space GI:** traces only what is on screen. Cheap and needs no scene data, but light disappears at the screen's edge and changes as the camera pans, which an RTS camera does constantly.

## 4. Constraints

- **60 FPS at high quality on the laptop at 2560 × 1440** (V-B), and about 120 FPS at medium. Today's GPU frame there (V10, p50): Overlook 3.7 ms, Hall 4.6 ms, the 50k field with 256 lights 9.9 ms, against 16.6 ms.
- **The Mac stays efficient** (owner, 2026-12-11): GI is measured there before and after, pass by pass, against section 9's numbers.
- **One look on every platform.** A Mac or Iris Xe build must not lose GI because it lacks ray tracing hardware; hardware ray tracing may make the laptop faster, never different.
- **Live iteration stays:** shaders, lights, the sky and the scene reload while running, and GI follows within a second, with no bake.
- **Scale stays:** the 50k benchmark keeps its budget; GI's cost must not grow with the number of objects drawn each frame.
- **No throwaway, third-party code unchanged, threads studied per part,** as in every milestone.

## 5. Owner decisions

These change what players and designers see, the frame budget, or the milestone's size.

### GI-A — The technique

| Option | What players see | Strengths | Costs |
| --- | --- | --- | --- |
| (a) Baked lightmaps and probes | The best still image | Cheapest at run time | No time of day or moving lights; a bake after each edit breaks live iteration; a second UV set per mesh |
| (b) **Probe grids updated every frame (DDGI-style), recommended** | Bounce light and colour, dark interiors, following the sun and lights | Fully dynamic, no bake; a fixed cost per frame, set by the number of probes and rays, not by the objects drawn; the usual choice for this class of engine | Diffuse only by itself; light changes take a fraction of a second to settle; probe spacing limits detail (AO covers the rest) |
| (c) Screen-space GI only | Some bounce near what is on screen | Smallest work and cost | Light vanishes at the screen's edge and shifts as the camera pans; no indoor darkening off screen |
| (d) Voxel cone tracing | Diffuse and glossy bounce | Dynamic | Per-pixel cost and memory well above (b); leaks through thin walls; voxelizing 50k objects every frame |
| (e) Distance fields and a surface cache (Lumen-like) | The fullest result | Diffuse and glossy over wide areas | Several milestones of work; per-mesh distance fields added to the import pipeline |

**Recommendation: (b).** It meets every need in section 2 at a fixed cost, and the later steps (glossy reflections, screen-space detail, hardware tracing) add to it rather than replace it.

### GI-B — How the probes see the scene

Each probe ray must find the first surface it hits and that surface's light. The choice is what it searches.

| Option | Platforms | Strengths | Costs |
| --- | --- | --- | --- |
| (i) Hardware ray tracing only | Windows RTX only | Exact geometry; simplest tracing code | The Mac and Iris Xe get no GI, which breaks one look on every platform; cannot be built or checked on the Mac |
| (ii) **A coarse voxel copy of the scene around the camera, traced in compute, recommended** | Every GPU | One path everywhere, buildable and measurable on the Mac first; the voxel copy is built from the render world on the GPU, so its cost follows the voxels changed, not the objects drawn | Coarse: 0.25 m near the camera, coarser further out, so walls thinner than that need care (section 10); voxelizing on the GPU without geometry shaders, which the M1 lacks |
| (iii) Distance fields per mesh | Every GPU | Sharper, fewer leaks | A generation step at import and its memory; more work than (ii) |
| (iv) (ii) everywhere, hardware ray tracing added later on GPUs that have it | Every GPU | (ii)'s single look, with the laptop faster later | The second path is built only if the laptop misses the budget |

**Recommendation: (ii), with (iv) as the trigger** if the Windows measurement misses GI-D's budget.

### GI-C — What this milestone covers

| Option | Contents | Strengths | Costs |
| --- | --- | --- | --- |
| (a) **Diffuse GI, recommended** | Bounce from the sun, the sky, local lights and glowing surfaces; dark interiors; sky reflections dimmed where the probes see no sky | The largest visible change; reflections stop shining indoors at almost no cost | Glossy surfaces still reflect the sky, only dimmed, not the room |
| (b) (a) plus glossy reflections | (a), and rough reflections of the room from the probes or the voxels | Polished floors and metals look right indoors | About half again the work; more GPU time |
| (c) (a) plus screen-space detail | (a), and a short screen-space pass for bounce finer than the probes | Contact bounce under furniture and units | A second technique to tune; fades at the screen's edge |

**Recommendation: (a)**, with (b) and (c) as later steps whose triggers are a game's need.

**Decided 2026-12-11: (b).** The owner asked for reflections together if possible. They are: the voxel copy that GI-B builds for the probes is also what reflection rays are traced through, so reflections need no second copy of the scene. They come as glossy reflections, from rough to fairly smooth surfaces: polished floors, metal, wet stone showing the room's light and colour instead of the sky. A reflection ray per pixel at half resolution, accumulated over frames by TAA's history like ambient occlusion, falling back to the probes for the roughest surfaces and to the sky where a ray leaves the voxel copy.

*Not now: mirror-sharp reflections* (a mirror, still water, a lacquered floor showing a crisp image). The reason: the voxel copy is 0.25 m at its finest, so anything it reflects is blurred at that size. A sharp image needs either screen-space reflections, which show only what is on screen and vanish at its edges (the RTS camera's weak point, as for GI-A (c)), or hardware ray tracing, which the M1 Pro lacks and so could not be built or checked here first. Both add to (b) without replacing it; the trigger is a game that needs sharp reflections.

### GI-D — The frame budget

GI's own passes on the laptop at 2560 × 1440, on slow frames (p95), inside V-B's 16.6 ms frame:

| Option | High | Medium | Low | Strengths | Costs |
| --- | --- | --- | --- | --- | --- |
| (a) **2.0 ms / 1.0 ms / off, recommended** | 2.0 ms | 1.0 ms | Off (today's look) | The same share as the shadows' budget; the 50k field stays near 12 ms | Fewer probes or rays at medium, so slower settling |
| (b) 1.0 ms / 0.5 ms / off | 1.0 ms | 0.5 ms | Off | More room for later features | Visibly coarser or slower to follow changes |
| (c) 3.0 ms / 1.5 ms / off | 3.0 ms | 1.5 ms | Off | Finer probes, faster settling | Less room for what comes after |

### GI-F — The reflections' budget · *confirmed 2026-12-11*

GI-D's 2.0 / 1.0 ms covers diffuse GI. Reflections are traced per pixel every frame, so their cost is separate: **proposed 1.0 ms at high, 0.5 ms at medium (quarter resolution), off at low**, so GI with reflections takes at most 3.0 ms at high on the laptop and the 50k field stays near 13 ms of its 16.6. The owner confirmed it on 2026-12-11; a smaller cost is welcome where G5 finds one cheaply, but no extra work goes into shrinking it.

**The Mac's guard (with (a)):** on the M1 Pro, in Release at high quality and 2560 × 1440, both showcase scenes keep at least 85% of section 9's frame rate, so GI adds at most about 18% to the GPU frame there (2.7 ms in Overlook, 3.5 ms in Hall). It is not an acceptance budget (planning decision 19), but it is checked at every GI step on the Mac, so a step that costs too much is caught before Windows measures it. It was, through 2026-12-21; the steps after that were built on Windows and have not run on the Mac yet. It is read from the whole frame's GPU time, because the Mac's driver gave compute passes no time of their own when this guard was set (section 9); both Mac drivers time every pass since 2026-12-25.

Section 9 shows the M1 Pro running these scenes about four times slower than the laptop. A GI that costs 2.0 ms on the laptop would cost about 8 ms here and take a quarter of Overlook's frame rate, so the guard holds only if GI's work per frame follows a time budget per device rather than a fixed number of rays (T3). Then the Mac traces fewer rays per frame than the laptop and settles more slowly after a change, while a settled image looks the same on both. Reflections cannot settle slowly the same way, since each pixel's ray is traced every frame; on the M1 Pro they run at quarter resolution if the guard needs it, which makes them softer there, not different. Neither was built: the owner keeps the tiers the same on the M1 Pro and records where it falls short as the Mac's limit (G4, 2026-12-11). Whether 85% holds with reflections on is known at G5's measurement and reported then.

### GI-E — Build mode

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) **Built directly, Mac first, one joint review at the end, recommended** | As M9; the Mac checks each step against its guard, Windows measures through each pull request | The owner sees GI on screen only at the review, unless asked earlier |
| (b) A review after the first visible result (G3) | The owner judges the look before the remaining steps | One more stop |

### GI-G — The long-term direction · *decided 2026-12-29*

The Battle's high view showed dark patches over the back rows with GI on (owner, 2026-12-29). Their cause and the fix are in section 11 ([the dark patches](#the-dark-patches-over-the-battles-back-rows-2026-12-29-windows)). The owner then asked for a direction that "should pursue the most promising solution even in the future". Two surveys compared five end states, each against published numbers from other engines; the comparison is in `out/suggestions/GIDirection.html` (local, with `GIDarkPatches.html` for the patches). The owner settled five decisions one at a time:

| # | Topic | Decision |
| --- | --- | --- |
| 1 | End state | **Layered GI** (owner: "Go with layered GI"). Three layers, in the order a pixel uses them. A screen-probe final gather at high quality: one probe per 16 × 16 pixels (built at 32 × 32, a delegated choice in [steps 6 and 7](#gi-g-steps-6-and-7--the-screen-probe-gather-2027-01-01-windows)), its rays traced through the screen first, then the voxel copy, then the world probes. The world probe cascades, made robust, as the far light, the cache and the fallback. A tracer behind one contract: the voxel walk today, a hardware ray query later only if it gives the same image. Weighed and not chosen: probes only (A), probes plus screen-space contact (B), hardware ray tracing first (D), and a surface-anchored cache instead of grid probes (E). |
| 2 | When | Steps 1–5 below are built now, inside Crowds, because they fix the Battle. The gather (steps 6–7) is its own GI step after the Crowds exit, with its own measurement (owner: "After the Crowds exit"). |
| 3 | Budget at high | Decided once the gather is measured on the laptop (owner: "Decide after measuring"). Until then GI-D's 2.0 ms and GI-F's 1.0 ms stand. The gather is built so that it can run at half or quarter resolution, so it can meet either answer. Measured 2027-01-01 ([steps 6 and 7](#gi-g-steps-6-and-7--the-screen-probe-gather-2027-01-01-windows)). **Owner, 2027-01-01:** not the current focus; high keeps the gather at 32-pixel tiles inside GI-D's 2.0 ms, and the numbers may change on better hardware ("That is not current focus, number can change if we hold better hardware"). |
| 4 | One look on every platform | Kept strict (owner: "Keep one look"): hardware ray tracing may only give the same answer faster. Reviewed when a Mac Vulkan driver offers ray queries or the target platforms change. |
| 5 | Units in GI's light | Under the gather, units on screen darken and tint the ground and each other through its screen traces, at no cost per unit (owner: "Units shade the ground"). Until the gather exists they only receive light, as since CR4. Units stay out of the voxel copy. |

**Build order.** Each step stays in the end state (the no-throwaway rule).
1. **Classification.** A probe with more than a quarter of its rays starting on or inside geometry is switched off. This replaces G8's own-voxel test, which missed probes lying exactly on the ground; a covered own voxel now counts as every ray starting inside. The F7 probe states view shows each probe as valid, moved or off.
2. **Relocation.** A probe nearer a surface than its clearance moves away from it, up to 45% of a cell, as DDGI does. It is switched off where that fails. One inside geometry stays off at its grid point: the voxel copy holds surfaces, not solids, so it cannot tell which way out is open. This also answers the slab seam G8 recorded as a known limit; the owner's hold on relocation of 2026-12-20 ("waits until a scene needs it") ends, since the Battle needs it.
3. **The shading bias:** scaled to each cascade's spacing and at least one voxel of the surface's level (the offset's length; straight off the surface it moves 0.2 to 1 of that, by the view's angle).
4. **The cascade blend zone:** at least one cell, with coarser cascades filling in where a finer one's probes are missing, or all eight around a point are off (one off probe's part goes to its cascade's others).
5. **The tracer contract.** One interface takes a ray and returns whether and where it hits, the surface's normal and material, and whether it started inside geometry. The probes, the reflections and their shadow rays call it.
6. **The gather prototype**, as the real pass behind the high tier, measured in the Battle (decision 3).
7. **Tiers:** high runs the gather; medium the probes alone or the gather at quarter resolution; low stays off; the Mac takes quarter resolution if its guard needs it.
8. **On a trigger:** a terrain heightfield for the far field, if many coarse probes stay off over open ground; a hardware ray query behind step 5's contract, kept only if its images match the voxel path within the engine's image check.

Dropped from the first survey: a screen-space bounce pass (SSIL). The gather's screen traces replace it, so building it would break the no-throwaway rule.

## 6. Delegated technical choices (recorded for confirmation)

These follow from the recommendations above and are the engineer's to decide; they are listed so the joint review can check them.

| # | Choice | Reason |
| --- | --- | --- |
| T1 | Probe cascades around the camera: three grids of 16 × 8 × 16 probes, 1 m, 4 m and 16 m apart, scrolling with the camera | An RPG camera needs detail near it; an RTS camera sees a wide area from above. Scrolling keeps the probes still in the world, so lighting does not crawl as the camera moves |
| T2 | Per probe, a small octahedral map of irradiance (8 × 8, RGB 11-11-10 float) and one of distance and its square (16 × 16, two 16-bit floats) | The published DDGI layout: the distance map is what keeps light from passing through walls |
| T3 | A budget of GPU time per frame for probe updates, held by the frame's own timing, not a fixed number of rays: probes near the camera and probes that changed are updated first, the rest in turn; each update blends into the last (97% kept) | A fixed cost whatever the scene, and the same settled look on a slower GPU (the Mac's guard, GI-D), which only settles more slowly |
| T4 | The voxel copy: a clipmap of four levels of 64³ voxels (0.25 m to 2 m), each voxel holding coverage, colour and emitted light, filled by rasterizing the render world's meshes once along each axis into an empty 64 × 64 viewport, only where objects moved or changed (changed at G1, which was planned as compute) | Rasterizing reuses the GPU culling, the vertex fetch and the material sampling the scene already has, and needs no geometry shader (the M1 has none): each triangle is drawn three times instead of choosing its dominant axis per triangle. Per-change updates, so 50k still objects cost nothing per frame |
| T5 | Light at a ray's hit: the sun through its shadow cascades, local lights through the existing light list, glowing surfaces from the voxel, and the probes' own previous light for further bounces; rays that leave the scene see the sky | Reuses M8's lighting, and gives many bounces for the cost of one |
| T6 | Shading: the sky's diffuse term is replaced by the probes' irradiance, still multiplied by ambient occlusion; the sky's reflection is scaled by how much sky the probes see | One change in `Material.hlsli`; material shaders unchanged |
| T7 | Quality tiers: low is today's look; medium has two cascades and half the rays; high is T1 to T5 | Low stays the safe fallback on any GPU |
| T8 | Debug views: probes drawn as spheres with their light, the voxel copy, indirect light alone, GI off; Ctrl+F7 times the new passes | Each part has a debug view (M8's exit rule) |
| T9 | A scene or lighting reload resets the probes near the change; shader reloads as any other | GI follows edits within a second (section 8) |
| T10 | GPU only; the CPU picks the probes to update (a few hundred indices per frame) | Nothing for the job system; no effect on the simulation or its determinism |

## 7. Step order

| Step | Contents | Shown by |
| --- | --- | --- |
| G0 | This note, the owner's decisions | — |
| G1 | The voxel copy: voxelization of the render world (T4), updates on change, its debug view | The voxel view of Hall and the 50k field; its time on the Mac |
| G2 | Probes: the cascades, ray tracing through the voxels, irradiance and distance maps, the probe view | Probes lit by the sun and the sky in Overlook |
| G3 | Shading with GI; sky reflections dimmed indoors | Hall's interior darker where the sky cannot reach, with colour from its walls |
| G4 | Local lights and glowing surfaces in the rays; time of day | A torch's bounce; a moving sun's bounce following it |
| G5 | Glossy reflections traced through the voxel copy, with the probes and the sky as fallbacks (GI-C (b)) | Hall's polished floor reflecting its lit pillars instead of the night sky |
| G5b | Scrolling cascades for wide maps; moving objects (built 2026-12-11) | An RTS-height camera panning across the 50k field with no crawling light |
| G6 | Quality tiers, reload behaviour, the remaining debug views (built 2026-12-11) | Each tier switched at run time; an edit showing within a second |
| G7 | Measurements: the Mac against its guard, then Windows against GI-D | Section 9's table repeated |
| G8 | The exit check | Section 8 |

## 8. Budgets and exit checklist (Windows, minimum-spec laptop, 2560 × 1440, Release)

| # | Measurement | Target (with GI-D (a)) |
| --- | --- | --- |
| 1 | GI passes, both showcase scenes and the 50k field, high | ≤ 2.0 ms on slow frames |
| 2 | The same at medium | ≤ 1.0 ms on slow frames |
| 3 | The whole frame at high, showcase scenes and the 50k field | ≤ 16.6 ms on slow frames (V-B, unchanged) |
| 4 | An edit to a light, the sky or the scene | GI visibly follows within 1 s |
| 5 | CPU preparation, 50k field | No regression against M8 (V10's 2.64 / 3.05 ms) |
| 6 | The Mac's guard (section 5, GI-D) | ≥ 85% of section 9's frame rate; GI ≤ 20% of the GPU frame |

**Exit checklist:**

1. Hall's interior is darker where the sky cannot reach and takes colour from its walls; Overlook's sunlit ground lights the undersides near it.
2. A moving sun, a moving local light and a glowing surface each change the bounce light within a second.
3. No light passes through a 0.25 m wall in the test room; no visible crawl while an RTS-height camera pans.
4. Every measurement above recorded and inside its target.
5. Each GI part has a debug view; validation clean; the captures rebaselined, with the new reference images reviewed by the owner.
6. The lighting guide explains GI's settings and limits for designers.

## 9. The Mac before GI (2026-12-11)

The reference every GI step on the Mac is compared with. M1 Pro (KosmicKrisp, Vulkan 1.4), Release from `a7aa874` plus the F9 close-out kit (no renderer change), high quality unless marked, TAA with sharpening 0.5, the editor closed unless marked. Each case ran twice for 6 s, the order reversed in the second trial; the two trials agree within 0.8 ms. The display is 3840 × 2160 at 60 Hz: the native cases fill it with vsync on, so their frame rate cannot pass 60; the 2560 × 1440 cases (the laptop's resolution) run in a window without vsync. Evidence: `Benchmark3D.py`'s showcase profile, now with each pass's time in its result.

| Scene | Case | FPS | GPU frame, typical / slow (ms) | CPU preparation, slow (ms) |
| --- | --- | --- | --- | --- |
| Overlook | 3840 × 2160, high | 34.2 | 28.8 / 29.9 | 2.35 |
| Overlook | 2560 × 1440, high | 62.8 | 15.2 / 16.7 | 2.31 |
| Overlook | 2560 × 1440, high, edit mode | 69.2 | 13.8 / 15.3 | 2.50 |
| Overlook | 2560 × 1440, medium | 68.1 | 14.0 / 15.4 | 2.26 |
| Hall | 3840 × 2160, high | 23.4 | 42.0 / 43.9 | 0.36 |
| Hall | 2560 × 1440, high | 49.3 | 20.0 / 21.0 | 1.43 |
| Hall | 2560 × 1440, high, edit mode | 49.2 | 20.0 / 21.1 | 1.84 |
| Hall | 2560 × 1440, medium | 55.7 | 17.8 / 18.7 | 2.44 |

Passes at 2560 × 1440, high, typical frame (ms):

| Scene | Shadows | Local shadows | Depth | Scene | Outlines | Temporal | Output | Whole frame |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Overlook | 1.00 | 0.07 | 1.63 | 8.04 | 0.76 | 2.18 | 0.84 | 15.2 |
| Hall | 0.25 | 0.35 | 2.15 | 13.13 | 0.18 | 2.43 | 0.65 | 20.0 |

What this shows:

- **The M1 Pro is about four times slower than the laptop** on these scenes (Overlook 15.2 against 3.7 ms, Hall 20.0 against 4.6 ms in V10), so its numbers guard GI's cost here and never stand in for the laptop's.
- **The Mac is under 60 FPS before GI** in Hall at 2560 × 1440 (49 FPS) and in both scenes at its native 4K (34 and 23 FPS). The Scene pass takes most of it (8.0 and 13.1 ms). That is not GI's to fix; a lighter Scene pass on Apple's GPUs would be its own work, if the owner wants the Mac at 60 FPS.
- **Compute passes show no time here.** Ambient occlusion, its blur, Exposure, Depth range, Outline edges and Bloom read 0.00 ms; their time lands in the whole frame (the named passes sum to 14.5 of Overlook's 15.2 ms). Apple's GPUs time work at encoder boundaries, and the driver reports equal timestamps around a compute dispatch. GI's passes are mostly compute, so on the Mac the guard reads the whole frame (GI-D); Windows times each pass as before. (Both Mac drivers time every pass since 2026-12-25.)
- **Edit mode costs nothing more.** Hall is the same; Overlook is faster, its Scene pass 6.8 against 8.0 ms although the editor camera sees more meshes (3,463 against 2,859). The cause is not traced; the game's systems, Overlook's fog of war among them, do not run while editing. This is the Mac's reading of M9's measurement 2, which Windows takes with `Benchmark3D.py showcase <label> --edit`.

## 10. Risks

| Risk | Effect | Answer |
| --- | --- | --- |
| Light through thin walls | Bright seams indoors | The probes' distance maps (T2), probes moved out of walls, and a test room with 0.25 m walls in the exit check |
| Probes inside geometry | Dark blotches | Probes with more than a quarter of their rays starting on or inside a surface are switched off, and those nearer a surface than their clearance are moved away, as DDGI does (GI-G steps 1 and 2, 2026-12-29; G8's own-voxel test is replaced). Not caught: a probe in the empty middle of a solid thicker than its clearance, since the voxel copy holds surfaces, not solids |
| Many still meshes about a unit's size | Mottled patches in the light on the ground near them, seen in shadow: the voxel copy holds each as a few blocks, which shade the probes and the reflections unevenly (the frozen Battle, 2026-12-31: [CrowdsDesign.md, section 8](CrowdsDesign.md#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25)) | Animated units stay out (CR4), and `StaticMeshComponent::Bounce` set to Off leaves out others. The screen-probe gather (GI-G steps 6–7) gives such meshes their near light from the screen |
| Slow settling | Light lags a fast change by a few frames | Probes near a change start afresh (G6); the debug view shows probe age. T3's changed-first order is not built: GI follows edits within a second without it (G8, measurement 4) |
| The M1's compute throughput | The Mac's guard missed | No tier is lowered for the M1 Pro (owner, 2026-12-11, G4): where it falls short, the shortfall is recorded as the Mac's limit (G8) |
| Voxelizing without geometry shaders | Slow or holey voxel copies | Each triangle rasterized along all three axes (T4); measured at G1 before probes are built on it |

## 11. Implementation record

### G1 — The voxel copy (2026-12-11, built on macOS)

`VulkanVoxels` owns the copy; `Raven/Voxels.hlsli` is its layout for shaders.

- **Storage.** Four levels of 64³ voxels, 0.25, 0.5, 1 and 2 m, each two `r32ui` 3D images kept in the general layout: the colour as the running mean of the surfaces in the voxel (8 bits a channel, their count in the top byte, which is the coverage), and the brightest surface's emitted light as RGB9E5. Both are written with atomics (a bounded compare-and-swap loop for the mean, a maximum for the light), so the copy does not depend on the order the GPU draws in, and a level filled again looks the same. Plain stores were tried first: sync validation reports the overlapping writes of one draw's triangles as hazards, and the result changed with draw order.
- **Filling (T4).** The render world's meshes go through one more GPU culling view (the level's box) and are drawn three times, once along each axis, into a 64 × 64 render area with no attachments; the fragment program samples the material's base colour and emission, clips cut-outs as the shaded view does, and writes the voxel the pixel falls in. Each triangle is drawn along every axis rather than its dominant one, which needs no geometry shader and leaves no holes where a surface faces sideways to the chosen axis. Material vertex offsets (wind) are not applied: a coarse copy does not need them.
- **What stays out (2026-12-25).** Animated units, and meshes set to it (`StaticMeshComponent::Bounce`), are neither drawn into the copy nor counted as changes ([CrowdsDesign.md, CR4](CrowdsDesign.md#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25)).
- **When.** The GPU scene reports the boxes of objects that moved, changed or were removed since the last frame; a level whose box meets one is filled again. A new world, a changed mesh, a material change, or more than 4,096 changed objects mark every level; a character's mesh changing with its pose is a moved object ([A3](SkeletalAnimationDesign.md#a3--compute-skinning-2026-12-23-built-on-macos)). Each level is centred a quarter of its width ahead of the camera (so a high RTS camera spends less of it on the sky) and moves only when that point is a step (8 voxels) from its centre, snapping to the step grid. At most one level is filled a frame, the one stale longest (the finest first on a tie), and it counts as filled only once its frame is submitted.
- **Tiers.** On at medium and high, off at low; the voxel view turns it on at any tier.
- **Debug view.** F7's *voxels* marches each pixel's ray through the levels, finest first, and shows the first covered voxel's colour shaded by the face it was entered through, plus its emitted light; it writes the voxel's depth, so TAA follows the camera over it.

**Measured on the Mac** (M1 Pro, Release, 2560 × 1440, high, TAA, two 6 s trials as in section 9):

| Scene | Before G1: FPS, GPU typical / slow (ms) | With G1 | Voxels pass, typical / slow (ms) |
| --- | --- | --- | --- |
| Overlook | 62.8, 15.2 / 16.7 | 62.7–62.8, 15.3 / 16.5 | 0.00 (nothing changes, so nothing is filled) |
| Hall | 49.3, 20.0 / 21.0 | 49.1–49.6, 20.0 / 21.1 | 0.00 |
| 50k field, every object animated | 35.1–35.2, 26.2–26.3 / 27.3–27.4 | 34.3–34.9, 26.2–27.0 / 27.6–28.7 | 0.07–0.22 / 1.1–1.7 |

The 50k field (`Benchmark3D.py`'s stress scene, field layout, 256 lights) was measured against a snapshot of the commit before G1 built the same way; it is the worst case, since all 50,000 objects move every frame and so a level is filled every frame. That costs at most 2.5% of its frame rate, inside the guard (GI-D); the still showcase scenes cost nothing. Unlike the compute passes in section 9, the voxel pass is a draw and the Mac times it. CPU preparation is unchanged (4.0–4.4 ms typical in both).

What G1 leaves for later: moving objects make their level lag by up to four frames, one level a frame (G5b revisits this with the cascades); a voxel holds one colour, so a thin wall's two sides share it (the probes' distance maps, T2, keep light from crossing).

**On Windows (2026-12-12, the test laptop, G1's own commit against its parent, PR 9's tip).**

- **Built and checked:** x64-release and x64-debug build with warnings as errors; CPU tests 13/13 in both. `Test-Live3D.py x64-debug` passes: every reload case, all ten views including *voxels*, and both validated runs (TAA, SMAA) under synchronization validation with no message. The RTX 3070 Ti Laptop GPU has `fragmentStoresAndAtomics`; the voxel view shows the Puzzle's spheres, gate and floor as 0.25 m blocks in their base colours.
- **Device features:** G1 added `fragmentStoresAndAtomics` to the three hand-kept feature lists. CQ2-RRES-13 step 1 was due "before the next device feature", so it landed on Windows before G2's checks: one `VulkanFeature` table drives selection, the rejection message and the create chain.
- **The first live runs timed out at the material reload.** The cause was not G1. The worktrees were checked out with `core.autocrlf=true`, and `.gitattributes` kept LF only for levels and projects, so materials, sound events and asset sidecars arrived with CRLF. The check edits `Paint.ravenmaterial` by its LF bytes, so the edit changed nothing. Those formats are now pinned to LF.

**Measured on Windows** (Release, 2560 × 1440, high, TAA; `Benchmark3D.py`, three trials a run). The laptop's speed drifted during the session (other programs, the Razer Cortex power plan), so builds were run back to back, both orders, and the last round on a quiet machine is the reading:

| Scene | Before G1: FPS, GPU typical / slow (ms) | With G1 | Voxels pass, typical / slow (ms) |
| --- | --- | --- | --- |
| Overlook | 161–165, 3.63–3.76 / 4.02–4.24 | 163–165, 3.73–3.80 / 4.16–4.32 | 0.00 (nothing is filled) |
| Hall | 146–165, 4.43–4.63 / 4.87–5.44 | 138–152, 4.66–4.70 / 5.40–5.50 | 0.00 |
| 50k field, every object animated, 256 lights, 8 shadowed | 94–97, 9.63–10.08 / 10.61–10.79 | 96–100, 9.34–9.84 / 10.61–10.93 | 0.01 / 0.50 |

- **The 50k field fills one level a frame, in turn.** The three fine levels near the camera hold few objects and take 0.01 ms. The 2 m level spans 128 m of the field and takes about 0.5 ms, so the pass costs 0.5 ms one frame in four (0.13 ms a frame on average, about 1.0 ms at most). CPU preparation is unchanged: 2.7–3.0 ms typical against 2.7–2.9.
- **Hall's Scene pass reads about 0.1 ms more with G1** (2.87–2.96 against 2.71–2.86 ms typical, G1 run first). An earlier round with G1 second showed 0.24 ms, most of it the laptop warming. G1 draws the same scene pipelines, so the remainder is not explained. It is inside GI-D and is checked again at G7, where per-pass times are the measurement.

### G2 — The probes (2026-12-11, built on macOS)

`VulkanProbes` owns the grids and their atlases; `Raven/Probes.hlsli` is their layout and the light they give a point, `ProbeUpdate.hlsli` what the two update passes share.

- **Grids (T1).** Three cascades of 16 × 16 × 8 probes (eight in height, Z up; T1's 16 × 8 × 16 written Y-up), 1, 4 and 16 m apart. Each is centred a quarter of its width ahead of the camera, as the voxel levels are, and moves a whole cell at a time. A probe keeps its cell in the world: its slot is the cell wrapped into the grid, so the probes a move keeps keep their light and the slots it frees take the new cells. Which cell a slot holds is checked by a tag in the light map's alpha, 1 plus the parity of how many grids the cell lies from the world's origin along each axis; a slot whose tag does not match is missing until its turn and gives no light. A jump of a grid or more clears both atlases.
- **Maps (T2).** Each probe has an 8 × 8 octahedral light map and a 16 × 16 map of distance and its square, each with a one-texel border copied across the octahedron's edges so filtered reads stay inside the tile. Two atlases (1280 × 480 and 2304 × 864) hold all three cascades, read through the bindless set. The light is RGBA 16-bit float rather than T2's 11-11-10, since alpha carries the tag. The distances are written as 32-bit words through an image created with a mutable format and read as two 16-bit floats. The light is stored as irradiance over π in cd/m², as the sky's diffuse map is.
- **Updates (T3, T10).** 64 rays a probe, a spherical Fibonacci set turned by a new random rotation each frame. High updates 512 probes a frame, half in the finest cascade and a quarter in each of the others; medium 256 over two cascades; low none. Each cascade takes its turn in a contiguous run of slots that wraps, so the CPU sends three ranges in push constants instead of T10's list of indices. The counts are fixed rather than held to a time budget, because the Mac could not time compute passes when this was built (section 9); Windows can time them, and so can both Mac drivers since 2026-12-25, so G6 can make them a budget on either platform. Every probe updates every 4 to 16 frames, so each update keeps 90% of the old light, not T3's 97%, to settle in about a second.
- **Rays (T5).** Each ray walks the voxel levels in order, the finest level holding the point. A coarse voxel whose centre lies inside the next finer level counts as empty, since the finer level already walked it. At a hit, the voxel's colour times the sun, the probes' own light at that point (the further bounces), plus the voxel's emitted light. The sun's visibility comes from a second walk through the voxels toward it, not from the shadow cascades as T5 planned: the cascades follow the view and cover only what it sees, and a probe's rays leave it. A ray that hits nothing sees the sky's reflection map, blurred about as much as one ray stands for. Local lights are G4's.
- **Blend.** One group per probe: each light texel averages the rays by their cosine to it. Each distance texel averages the rays' distances, capped at two spacings, by the cosine to the 20th power; DDGI uses 50 with 256 rays, and 64 rays need a wider lobe. Then each map is written with its border.
- **Reading (for G3).** `RavenProbeIrradiance` takes the finest cascade around a point, moved off the surface toward its normal and the viewer. It weights the eight probes around it by position, by whether the surface faces them, and by Chebyshev's bound on their distances, as DDGI does, skips missing probes, and returns how much of the light came from probes held, so G3 can fall back to the sky where the grids have none. G2 uses it only for the rays' further bounces.
- **Debug view.** F7's *probes* draws each probe over the shaded scene as a sphere lit by its light map, missing probes in dim magenta; a coarser probe inside a finer grid is not drawn. It turns the voxel copy and the probes on at any tier.
- **Also changed.** The voxel levels' boxes moved from the voxel view's push constants into the frame's uniform, which the probe passes read too. The voxel view's faces are now shaded for Z up (its tops were lit as sides). Both grid walks stop at the grid's edge, after the probe view was found drawing one cell past it: rounding can put the last boundary a hair inside the exit.

**Measured on the Mac** (M1 Pro, Release, 2560 × 1440, high, TAA, two 6 s trials as in section 9):

| Scene | Before G2 (section 9, G1): FPS, GPU typical / slow (ms) | With G2 | Change in FPS |
| --- | --- | --- | --- |
| Overlook | 62.8, 15.2 / 16.7 | 56.4–56.9, 17.1–17.3 / 18.3–18.4 | −10% |
| Hall | 49.3, 20.0 / 21.0 | 46.1–46.5, 21.2–21.3 / 22.4–22.5 | −6% |
| 50k field, every object animated (G1's snapshot against G2's) | 34.5–34.7, 26.4–26.8 / 28.1–28.2 | 32.5–32.8, 28.0–28.7 / 29.6–30.0 | −6% |

Both passes are compute, so the Mac reads their cost in the whole frame, about 1.3 ms in Hall and 2.0 ms in Overlook for 512 probes, 32,768 rays and their walks toward the sun. Overlook costs more, most likely because its rays cross open air through every level to reach the sky. In the field, where the voxel pass draws every frame, the Mac's timer puts the probes' time into the voxel pass before them: 0.07–0.22 ms typical without probes, 1.8–2.3 ms with, the same 1.5–2 ms. That is inside the guard (85% of section 9's frame rate: 53.4 and 41.9 FPS), so the Mac keeps high's settings; the risk in section 10 needs no Mac-only medium. At the laptop's four times the speed this is about 0.3–0.5 ms, under GI-D's high budget before G3 adds shading.

Seen in Overlook: probes in the open air above it see the sky over their top halves and the ground below (checked by drawing which rays hit); Hall's probes are dark, since its light is lamps, which G4 adds to the rays.

What G2 leaves for later: probes inside walls are not yet moved out or switched off (section 10; G3 shows whether they need it); a changed area is not updated first (T3), only in turn; the probes are traced but nothing is shaded with them until G3.

**On Windows (2026-12-12, G2's own commit against PR 9's tip, the build before GI).**

- **Built and checked:** both builds with warnings as errors, CPU tests 13/13 in both; `Test-Live3D.py x64-debug` passes with all eleven views, *probes* included, and both validated runs clean. The probe view shows the Puzzle's grids lit by the sky above and the ground below.
- **The probe passes cost less here than the Mac's whole-frame reading suggested.** Windows times them: 0.33–0.35 ms typical in Overlook and Hall, and 0.42 ms typical (0.80 ms in a slow frame) in the 50k field, for 512 probes a frame on high. With G1's pass that is about a quarter of high's 2.0 ms (GI-D).

| Scene (Release, 2560 × 1440, high, TAA) | Before GI: FPS, GPU typical / slow (ms) | With G1 and G2 | Probes pass, typical (ms) |
| --- | --- | --- | --- |
| Overlook | 163–165, 3.65–4.00 / 4.03–4.49 | 149–165, 3.95–4.26 / 4.43–4.80 | 0.35 |
| Hall | 144–164, 4.36–4.77 / 4.86–5.63 | 137–165, 4.59–4.87 / 5.04–5.71 | 0.33 |
| 50k field, every object animated | 95–99, 9.48–9.89 / 10.44–10.75 | 91–92, 10.23–10.35 / 11.13–11.48 | 0.42 |

- **CPU preparation in the 50k field read 0.5–0.9 ms higher with G2, in both orders of running.** The extra time was in world transforms and scene gathering, which G2 does not touch. With both builds capped at 75 FPS so they pace alike, G2's first trial was faster than every trial before GI (0.84 against 1.05–1.10 ms of world transforms) and its next two slower (1.35–1.37). The same build moves between the two, so this is the laptop placing the job workers on its efficiency or performance cores, not a cost of G2. At the cap the GPU frame is 0.5 ms longer (8.25–8.40 against 8.74–8.82 ms), which is the probes' time.

### G3 — Shading with the probes (2026-12-11, built on macOS)

- **Diffuse light (T6).** Where the probes hold light, it replaces the sky's diffuse light, still under ambient occlusion; where they hold none (outside the grids, missing probes), the sky as before. `RavenProbeIrradiance` now returns the light, the sky's share and how much of it came from probes held. Each cascade is faded into the next within one cell of its edge, and the share its missing probes cannot give passes to the coarser cascades, so neither a grid's edge nor a missing probe shows a seam.
- **Not per pixel.** T6 planned one change in `Material.hlsli`. Read per pixel inside the scene pass, the probes cost the M1 Pro 6.2 ms at 2560 × 1440 (Overlook's Scene pass 8.2 → 14.5 ms): 2.1 ms of it the distance reads, 1.1 ms the tag checks, the rest the light reads and their weights in an already heavy shader. A compute pass, `ProbeLight.comp.hlsl`, now writes the light at ambient occlusion's reduced size (half at high) on the same texels, so the scene pass upsamples both with the same depth weights (`RavenReducedLighting`). It rebuilds each texel's surface and normal from the depth prepass and reads the probes at every second texel along each axis, a quarter of them; the others weigh those four by depth, as the scene pass does, and read the probes themselves only where none continues their surface. Each group reads 8 × 8 texels and writes the 14 × 14 between them, so every thread reads once; a first version with 16 × 16 groups and 81 reading threads was slower than reading every texel. The pass costs 0.6 ms and the upsampling 0.2 ms in the scene pass, against 6.2 ms. The cost: the normal comes from depth, not the normal map, so a normal-mapped surface's bumps no longer show in its diffuse sky or bounce light (direct light, ambient occlusion and reflections keep them). Views without the depth prepass, GI off and low quality light from the sky per pixel, as before G3.
- **Reflections (T6).** The blend counts the share of each texel's rays, cosine-weighted, that left the voxel copy for the sky, and keeps it in the light map's alpha above the tag (tag plus half the share). The light pass writes how much of the sky's reflections reach a surface, 1 where no probes cover it, and the scene pass scales the sky's reflections by it, so a roof keeps them out of a hall.
- **Limits.** A probe's light is capped below half precision's largest value (6 × 10⁴): a ray that lands beside a lamp could otherwise store infinity, which the bounces spread as NaN.
- **GI off.** `--gi on|off` (`RendererConfig::GlobalIllumination`): off keeps the voxel copy and the probe view but no probes trace or light the scene. The probes' rays turn every frame, so a still view's frames differ a little (up to 8 of 255 in a few pixels, with TAA); the live check needs identical frames, so it passes `--gi off` with `--anti-aliasing none`. Without it the live check timed out on its first unchanged screenshot.
- **Also changed.** Slots and tags use masks, the grid's sides being powers of two, and the light map's place for the normal is found once per cascade instead of once per probe; the probe update got 0.2 ms faster.

### G4 — Local lights and glowing surfaces in the rays (2026-12-11, built on macOS)

- **Local lights (T5).** At a ray's hit, every point, sphere, spot and rectangle light that reaches it adds its light, with the shading's falloff and shapes (`LightShapes.hlsli`, now shared). Whether the light reaches it is a walk through the voxel copy toward the light, stopped short of it by its size and half a metre so the lamp around it does not hide it; T5 planned the existing shadows, which, like the sun's cascades in G2, cover only what the view sees. No light counts as nearer than half a voxel, since a voxel face stands for its whole voxel.
- **Lights outside the view.** The frame's light buffer lists the view's lights, then those outside it whose range touches the box the grids cover, up to 1,024 in all. The clusters, the shading and the shadows still use only the view's; the rays use all (`Probes.Z`).
- **Glowing surfaces.** The voxels' emitted light, as in G2.
- **Time of day.** The rays read the sun each frame, so the bounce follows it as the probes update, in about a second at high. Not yet shown with a moving sun.

**Measured on the Mac** (M1 Pro, Release, 2560 × 1440, high, TAA, one 6 s trial each, run back to back; the GI-off run keeps the voxel copy):

| Scene | Section 9 | GI off (voxels only) | G3 and G4, 512 updates (high) | 256 updates | Guard (85%) |
| --- | --- | --- | --- | --- | --- |
| Overlook | 62.8 FPS | 58.8 FPS, 16.4 ms | 50.7 FPS, 19.3 ms | 52.5 FPS, 18.5 ms | 53.4 FPS |
| Hall | 49.3 FPS | 47.9 FPS, 20.6 ms | 42.6 FPS, 23.1 ms | 43.6 FPS, 22.5 ms | 41.9 FPS |

Hall keeps the guard; Overlook misses it by 2.7 FPS at 512 updates and by 0.9 FPS at 256. Overlook's GI costs 3.0 ms of its frame at 512: the update 1.8 ms (1.0 ms at 256), the light pass 0.6 ms, the scene pass's upsampling 0.2 ms. Overlook costs more than Hall because its rays cross open air through every voxel level.

**The owner kept 512 updates at high (2026-12-11):** the engine's tiers are not lowered to fit the M1 Pro; where the Mac falls short, the Mac is the limit, recorded as such. The guard stays a check that catches a costly step, not a target the tiers are cut to. 256 was tried and committed first, then reverted: in a still scene it gives the same image (settled screenshots differ by 0.07 of 255 on average in Hall, 0.03 in Overlook, where GI itself changes them by 2.4 and 0.9), but each probe updates half as often, every 16 frames near the camera instead of 8, so light follows a change half as fast: at the Mac's 55 FPS, halfway in about 1.9 s instead of 1.0 s and 90% in 6.4 s instead of 3.2 s, worked out from the update rates, not yet shown with a moving light. Probes that held nothing take their first light whole, so a scene's first load is quick either way.

Measured again with 512, GI off and on alternating, two trials each: Overlook 63.6–64.2 FPS off, 55.8–56.1 on (15.0–15.1 against 17.4 ms); Hall 52.5–52.6 off, 46.5–47.3 on (18.5 against 20.8–21.1 ms). The Mac ran faster this time than in the runs above, the passes GI does not touch included (Temporal 1.9 against 2.2 ms), so these numbers pass section 9's floors while the earlier ones did not: the same build's frame rate moves by about 10% between sessions on this Mac. Within each set of runs, GI at 512 updates costs Overlook 12–13% of its frame rate (2.3–2.4 ms) and Hall 10–12% (2.3–2.6 ms); at 256 it cost both 9–11%.

Frames with GI were first thought to shimmer: two screenshots a second apart differed in 2% of their values. The same happened with the probes frozen and a GPU-only load in their place, and not at a steady 60 FPS. Screenshots 20 frames apart land on opposite halves of TAA's eight jitter positions, whose settled images differ this much in any build; at 120 Hz the two had happened to land 120 frames apart. Compared on the same jitter position, GI adds the small noise above. *(2026-12-21: comparing on one jitter position also hid a flicker that GI's reflections added in step with the eight positions on floors at whole metres; see "The reflections' start" below G8. With GI off, the Physics scene's settled images move by at most 0.1 of 255 between the positions, except at edges.)*

What G3 and G4 leave for later: the light pass does not see normal maps; probes inside walls are still not moved or switched off (Hall's floor probes are dark, but their distance maps keep them from lighting anything); a moving sun and a torch are not yet shown (the exit checklist's item 2); the Windows build and its timings.

**On Windows (2026-12-12, f132226, against PR 9's tip).** Both builds with warnings as errors, CPU tests 13/13 in both, and `Test-Live3D.py x64-debug` with all eleven views and both validated runs clean. With G4's local lights in their rays, the probe update takes 0.36 ms typical in Overlook, 0.41 ms in Hall and 0.52 ms in the 50k field (0.86–0.93 ms slow frames); the light pass takes 0.11–0.12 ms in all three. GI so far adds about 0.5 ms to the typical GPU frame in Overlook (3.66–3.88 → 4.20–4.47 ms) and Hall (4.30–4.74 → 4.90–5.05 ms), and 0.6–0.8 ms in the 50k field (9.67–9.99 → 10.31–10.74 ms), against high's 2.0 ms. The per-pass times move a little between neighbours: since G2, Overlook's Depth pass reads 0.2 ms more and its Scene pass 0.15 ms less, so the whole frame is the reading. CPU preparation is unchanged (2.8–3.1 against 2.8–3.0 ms typical in the field).

### G5 — Glossy reflections (2026-12-11, built on macOS)

- **The pass.** `Reflections.comp.hlsl` runs after the probe light pass at ambient occlusion's reduced size, on the same texels and surfaces (`ReducedSurface.hlsli`, now shared with `ProbeLight.comp.hlsl`). Each texel's surface sends one ray through the voxel copy along the view's mirror direction, turned by up to 0.08 rad each frame so TAA blends the voxels' steps. The image holds the light the ray brings back, and in alpha whether it left the copy for the sky. The scene pass upsamples it with ambient occlusion's depth weights (`RavenUpsampleReduced`) and adds the sky's reflection, along its own direction and at its own roughness, for the share that escaped. F7's "reflections" view shows the reflected light alone.
- **Rough surfaces.** From roughness 0.4 the traced reflection gives way to the probes' light, fully at 0.8 (`RAVEN_REFLECTION_ROUGH_START` and `_END`, `Limits.hlsli`); above that the scene pass does not read the image. Before G5 every surface under the probes reflected the sky scaled by the share of it the probes saw; now a hall's pillars and floor reflect the hall.
- **Where the ray's light comes from.** Where the hit is a surface the view shows (its depth within a voxel and a half of the hit), the previous frame's lit image there, which has every light, shadow and material detail (`RenderImageRead::ComputePrevious`, a compute read of an image's previous slot). Elsewhere it is lit like the probes' rays, with two savings: no local lights, whose walks, one per light, cost Hall 12 ms on the M1 Pro (the probes still bring their bounce), and the sun's shadow cascade where one covers the hit, a walk toward the sun only where none does.
- **Reach.** A ray walks at most 16 m. Past that, still inside the copy, it takes the probes' light ahead for a surface facing along the ray, less the sky's share, which the scene pass adds. Rays through open air cost Overlook 3 ms before this.
- **Only where needed.** The scene image's alpha now carries the roughness each opaque surface was lit with (blended pipelines keep their opacity, specialization constant 2). A texel traces only where the previous frame shows a surface smoother than 0.8 at or beside its place.
- **Normals.** The mirror direction is about the normal rebuilt from depth, as in G3, so normal maps do not yet bend reflections.

**Measured on the Mac** (M1 Pro, Release, 2560 × 1440, high, TAA, reflections on and off alternating, two trials each, the same session):

| Scene | GI, no reflections | GI with reflections | Cost | Of it, the compute passes |
| --- | --- | --- | --- | --- |
| Overlook | 53.1–53.2 FPS, 18.8 ms | 43.2 FPS, 23.1 ms | 4.3 ms | 2.4 ms |
| Hall | 43.6 FPS, 22.9 ms | 35.6 FPS, 28.1 ms | 5.2 ms | 4.1 ms |

GI-F's 1.0 ms on the laptop is about 4 ms on this Mac (section 9's factor), so Overlook is near it and Hall over it; section 9's guard (53.4 and 41.9 FPS) is missed by both. Following the owner's rule for G4, the tier is not lowered for the M1 Pro: the Mac's numbers are recorded as its limit, and the laptop's measurement decides. The rest of Overlook's cost is in the scene pass (1.9 ms), which reads the image even where the surface turns out rough; Hall's is mostly the walk, with short rays between close walls but many of them. The pass's own timestamps cannot be read on the Mac: with this compute pass between render passes, KosmicKrisp's timer reports nonsense for it and the scene pass, so these numbers come from frame rates, and "the compute passes" from the depth pass's time, into which the Mac folds the compute work after it.

Seen: Hall's floor reflects its lit pillars and lamps instead of the night sky; the image is 5% brighter, its pixels moving by 4.7 of 255 on average. Overlook's ground and roofs are rough, so it moves by 0.4.

What G5 leaves for later: medium runs at ambient occlusion's half resolution, not GI-F's quarter (the scene pass's upsampling is shared with ambient occlusion's size); normal maps; moving objects reflect their voxels' lag (G5b); the scene pass's read where a surface turns out rough; the Windows build and its timings.

**On Windows (2026-12-12, 0386369, against PR 9's tip).** Both builds with warnings as errors, CPU tests 13/13 in both, and `Test-Live3D.py x64-debug` with all twelve views and both validated runs clean. The Reflections pass takes 0.42 ms typical in Overlook, 0.81 ms in Hall and 0.38 ms in the 50k field, inside GI-F's 1.0 ms on high.

| Scene (Release, 2560 × 1440, high, TAA) | Before GI: FPS, GPU typical / slow (ms) | With G1–G5 | Reflections pass, typical (ms) |
| --- | --- | --- | --- |
| Overlook | 165, 3.67–3.88 / 4.07–4.56 | 138–144, 5.16–5.22 / 5.81–6.03 | 0.42 |
| Hall | 151–165, 4.42–4.65 / 4.93–5.42 | 124–125, 5.96–6.40 / 7.00–7.35 | 0.81 |
| 50k field, every object animated | 97–98, 9.65–9.69 / 10.48–10.72 | 83–86, 11.29–11.40 / 12.21–12.33 | 0.38 |

- **GI and reflections together now add 1.3–1.5 ms to Overlook's typical GPU frame, 1.3–2.0 ms to Hall's and 1.6–1.8 ms to the field's,** against high's 3.0 ms for both (GI-D 2.0 and GI-F 1.0 ms).
- **Two neighbouring passes grew with G5.** The Scene pass reads the reflections (0.1–0.2 ms more), as planned. The Lights pass, which G5 does not change, reads 0.53 ms in the field against 0.22 ms with G4, and the showcase scenes' does not move. The frame totals agree with the pass times, so the time is real. The likeliest cause is the reflections' read of the previous frame's lit image, the first read that ties one frame to the one before; tracing it needs a GPU profile or G7's comparison with GI off in the same build.

### G5b — Wide maps and moving objects (2026-12-11, built on macOS)

- **Placement for high cameras.** Until G5b each voxel level and probe grid was centred a quarter of its width ahead of the camera. Overlook's camera stands 58 m up, so its three finer voxel levels and its two finer probe grids held only air, and its ground was lit through 2 m voxels and probes 16 m apart. `GlobalIlluminationView` now places both: a box half H metres wide still sits H/2 ahead of the camera, but moves toward the surface at the view's centre once the nearest surface drawn is more than H away along the view, fully at 2H. An RPG camera, whose nearest surface is a few metres off, keeps the old placement; an RTS camera's finer boxes sit on the ground it looks at, and its coarsest stay around the camera, from where they reach the ground. The depth range pass (T8) now also reads back the depth at the image's centre (its centre 32 × 32 texels); both depths are followed a tenth of the way each frame, so a unit crossing the centre does not throw the grids about.
- **Scrolling.** Each voxel level wraps in place: a voxel's texel is its world cell modulo 64 (`RavenVoxelTexel`), so a move keeps every voxel the level still covers. A move fills only the slab it newly covers, one axis a frame (a diagonal move takes two frames, each leaving a complete level); a jump of a whole level fills it all. Probe grids already scrolled this way (G2).
- **Moving objects.** A change now fills only the box of cells it reached (the union of the changed objects' old and new boxes, one cell wider), not the whole level. A fill clears its cells by copying from a buffer of zeros (up to eight wrapped boxes), culls the meshes by its box, and the voxelize program writes only inside it, so the voxels around keep their surfaces counted once. More than 4,096 changed objects still fill whole levels, one a frame.
- **Reflections as a cone.** Reflection rays are cones 0.08 rad wide (their jitter): where a level's voxels are smaller than the cone, the ray walks the next coarser level (`RavenTraceVoxelCone`). The cone grows no faster than half the ray's rise from its surface: a first version let a grazing ray off Hall's floor widen into voxels that still held the floor, which it then hit, and the floor reflected itself.
- **Fast pan.** The Samples free-flight camera moves eight times as fast with Shift (32 m/s), an RTS camera's pan.

**Measured on the Mac** (M1 Pro, Release, 2560 × 1440, high, TAA, G5 and G5b alternating, two trials each, the same session):

| Scene | G5 | G5b | Change |
| --- | --- | --- | --- |
| Overlook | 43.1–43.2 FPS | 40.7–40.8 FPS | +1.4 ms |
| Hall | 35.5–35.6 FPS | 35.8–35.9 FPS | −0.2 ms |
| 50k field, every object animated (full screen, 4K, vsync) | 19.1 FPS | 19.8 FPS | none measurable |

Overlook's cost is its reflections: with reflections off, G5b runs it at 52.6 FPS against G5's 53.2, so the probes cost as before. Its reflection rays now walk 0.25 m voxels near the ground where they walked 2 m ones; the cone took 0.3 ms of the 1.7 ms back. Hall's placement is unchanged.

**Seen.**
- **Overlook:** the units at the screen's centre are now lit through fine probes, so shadow falls between them and a little more light bounces; the image moves by 0.8 of 255 on average. Its voxel view shows 0.25 m voxels on the ground at the centre.
- **Panning:** after a 2.5 s pan at 32 m/s, frames differ from the settled image by 0.2 to 0.5 of 255 and settle within about 3 s, as before G5b (0.4 to 0.6); with GI off, 0.0 to 0.1. The difference is soft patches the size of a probe cell, newly entered probes converging, 1 to 3 of 255 where it shows.
- **The 50k field:** its far ground is lit evenly where G5 showed irregular dark blotches. Both builds still darken the far field against GI off, most likely because 2 m voxels see the dense rows of small objects as nearly solid.
- **Hall:** unchanged (1.6 of 255 against G5, TAA noise at the pillars' edges).
- **Validation:** no errors through the pans (validation on) or the live check.

What G5b leaves for later: probes near a change are not updated first (T3, with G6's reloads); the far field's darkening under dense small objects (thin geometry against coarse voxels, section 10); a moving camera seen as a video rather than as still frames; the Windows build and its timings.

**On Windows (2026-12-12, 6e4ff45, against PR 9's tip).** Both builds with warnings as errors, CPU tests 13/13 in both, and `Test-Live3D.py x64-debug` with all twelve views and both validated runs clean.

| Scene (Release, 2560 × 1440, high, TAA) | Before GI: FPS, GPU typical / slow (ms) | With G1–G5b | Voxels / Probes / Probe light / Reflections, typical (ms) |
| --- | --- | --- | --- |
| Overlook | 165, 3.67–3.89 / 4.04–4.54 | 131–139, 5.41–5.58 / 6.07–6.49 | 0.00 / 0.49 / 0.12 / 0.58 |
| Hall | 153–165, 4.30–4.64 / 4.76–5.31 | 125–127, 5.79–6.06 / 6.78–7.05 | 0.00 / 0.45 / 0.12 / 0.73 |
| 50k field, every object animated | 96–98, 9.69–10.41 / 10.43–11.18 | 81–83, 11.48–11.80 / 12.40–12.57 | 0.37 / 0.72 / 0.12 / 0.51 |

GI and reflections together add 1.5–1.9 ms to Overlook's typical GPU frame, 1.2–1.8 ms to Hall's and 1.1–2.1 ms to the field's, against high's 3.0 ms. With moving objects kept in the copy, the field's voxel pass now works every frame (0.37 ms typical, against 0.01 ms with G1's one level a frame) and its probes update more (0.72 against 0.52 ms). The field's Lights pass stays 0.3 ms above G4's, as at G5.

### G6 — Tiers, edits and the remaining views (2026-12-11, built on macOS)

- **Medium's reflections at a quarter (GI-F).** The reflections now have their own size: ambient occlusion's divided by the tier's `ReflectionScale`, 2 at medium, so medium traces them at a quarter of the output's size and high at half as before. The scene pass weighs their texels by ambient occlusion's depths at the texels they stand for (`RavenUpsampleReduced`'s scale), so they need no depth of their own.
- **Each tier at run time.** Shift+F7 already rebuilt the renderer for a tier (V10); the voxel copy and the probes belong to the context and carry over, and a grid the new tier drops is placed again when a tier brings it back. Checked in Hall with validation and its synchronization checks on: high, low, medium and high again, then every F7 view, then a tier change while a GI view showed, without an error.
- **Edits (T9).** Each probe now has a state word the CPU keeps and uploads each frame (`Raven/Probes.hlsli`, `RavenProbeState`): how many updates it has averaged since a change reset it, and how many frames ago it was updated. An update keeps n / (n + 1) of what the probe held after n updates since a reset, up to the settled 90%, so a reset probe's next update replaces its light and the following ones average with it. What resets probes:
  - **A new world, changed mesh or material** (the GPU scene's `Changes.Replaced`): every probe. The voxel levels refill as before (G1, G5b).
  - **A jump in the sun or the sky** (more than 5 degrees, or a quarter of their light, in one frame): every probe. A smaller change, such as a moving time of day, makes every probe count at most two past updates, so it follows about four times faster than settled probes and with less noise than a reset.
  - **An object or a local light that appeared, moved, changed or went:** the probes within a spacing of the box it reached (a light's box is its range). A change where none reached in the 8 frames before resets them; one that continues (a moving torch, a door swinging) makes them count at most two past updates, since a reset every frame would leave them with one update's noise. Lights are found changed by a key of everything that shapes their light, compared with the last frame's. More than 4,096 changed objects in a frame (the 50k field) reset nothing: such a scene's light changes everywhere all the time.
  - **A slot that takes another cell** as a grid scrolls starts its history again, as its tag already made it.
  Shader reloads are as any other (T9); the probes keep their light through them.
- **Views (T8).** F7 adds three: *indirect light*, the sky's and GI's light alone (diffuse and reflected, without the sun, local lights and emission); *without GI*, the shaded scene lit by the sky as at low, while the probes keep updating, so switching back shows GI at once; and *probe age*, the probe view's spheres coloured by how many frames ago each was updated, green now to red at 32 frames or more, with missing probes dim magenta as before. Neither the indirect nor the without-GI view adapts the exposure, so both compare with the shaded view at its exposure. Ctrl+F7 already listed GI's passes (Voxels, Probes, Probe light, Reflections); on the Mac their times read as section 9 describes.
- **Edits to try them with.** In the Samples' free flight, L switches every local light off and on, and K turns the sun 30 degrees about the vertical.

**Measured on the Mac** (M1 Pro, Release). The Mac's display is now 1920 × 1080, so a 2560 × 1440 window no longer fits it; these runs use 1600 × 900, G5b and G6 alternating, two trials each, the frame rate set by the GPU (it waits on the GPU for 9 to 12 ms of a 13 ms frame).

| Scene | High, G5b | High, G6 | Medium, G5b | Medium, G6 |
| --- | --- | --- | --- | --- |
| Overlook | 74.4–74.8 FPS | 74.2–74.7 FPS | 85.4–86.0 FPS | 90.7–93.0 FPS |
| Hall | 75.0–75.3 FPS | 74.6–75.0 FPS | 84.4–85.1 FPS | 92.0–92.1 FPS |

High costs what it did: the state words, 24 KB uploaded each frame, and their bookkeeping do not show. Medium is 7–9% faster, its reflections at a quarter. On Hall's floor, at 1280 × 720, medium's reflections look the same as high's.

**How fast GI follows an edit** (1280 × 720, high, the indirect light view, every second frame captured, each compared with the settled frame of the same TAA jitter):

| Edit | Change in the image (of 255) | Left after 4 frames | After 8 frames |
| --- | --- | --- | --- |
| Hall: every torch off (L) | 3.1 | 0.07 | 0.06 (noise 0.07) |
| Overlook: the sun turned 30 degrees (K) | 0.56 | 0.13 | 0.10 (noise 0.03) |

GI settles within about 8 frames of the edit: 0.2 s at the 35–43 FPS the Mac draws these scenes at 2560 × 1440, 0.13 s at 60 FPS, inside section 8's second. The frames are counted from the first that shows a change, which the first updates after the key bring. A first version capped every change's history at two updates, as continuing changes now do: Hall's torches then took about 8 frames to halfway and 80 to 90%, since the old light kept counting as two of the updates averaged; at G4's settled 90% alone, halfway took about a second.

What G6 leaves for later: T3's time budget for the updates, which needs per-pass GPU times the Mac cannot give (section 9), with Windows' measurement (G7); a new sky photograph is not counted as a change (its light follows at the settled rate); an edit made in the editor's inspector reaches GI the same way (objects, lights, the sun) but is not separately timed; the Windows build and its timings.

**On Windows (2026-12-12, `gi-windows`: G6 with the line-ending and device-feature fixes, against PR 9's tip).**

- **Built and checked:** both builds with warnings as errors, CPU tests 13/13 in both, the GPU determinism check, and `Test-Live3D.py x64-debug` with all fifteen views and both validated runs clean.
- **Each tier at run time:** scripted in Hall under validation with its synchronization checks (Debug). Shift+F7 went high → low → medium → high, as the log's "Graphics quality" lines confirm, then F7 through all fifteen views, then the same three tier changes with the indirect light view showing. No validation message and no warning.
- **High** costs what G5b did: 5.32–5.48 ms typical GPU in Overlook, 5.73–6.17 in Hall and 11.68–11.77 in the 50k field, against 3.65–3.94, 4.51–4.74 and 9.59–9.81 before GI.
- **Medium** (Release, 2560 × 1440, TAA), G6 against the build before GI at the same tier:

| Scene | Before GI: FPS, GPU typical / slow (ms) | G6 | Added to the typical frame (ms) | Probes / Probe light / Reflections (ms) |
| --- | --- | --- | --- | --- |
| Overlook | 165, 3.43–3.51 / 3.82–3.85 | 145–165, 4.29–4.60 / 4.84–5.22 | 0.8–1.2 | 0.46 / 0.08 / 0.16 |
| Hall | 164–165, 3.81–4.18 / 4.21–4.96 | 134–139, 4.72–4.89 / 5.35–5.80 | 0.5–1.1 | 0.41 / 0.12 / 0.22 |
| 50k field, every object animated | 101–105, 8.89–9.29 / 9.71–10.17 | 88–90, 10.61–11.08 / 11.47–11.90 | 1.3–2.2 | 0.67–0.78 / 0.08 / 0.23 |

  The showcase scenes keep medium's 1.5 ms (GI-D 1.0 and GI-F 0.5 ms). The field, where all 50,000 objects move, goes over it. Its voxel pass reads 0.28–0.66 ms by run, the same at both tiers, depending on which levels a run refills.
- **For G7: the probe update does not scale with its count.** Medium updates 256 probes over two cascades and high 512 over three, yet medium's update costs 0.41–0.46 ms in the showcase scenes against high's 0.46–0.48 ms, and 0.67–0.78 against 0.72–0.73 ms in the field. Whatever dominates is not the number of probes. T3's time budget, and medium's place inside its 1.0 ms, start from finding what it is.

### G7 — Measurements on Windows (2026-12-12 to 2026-12-19)

Release on the test laptop at 2560 × 1440 with TAA, `Benchmark3D.py` with each pass's GPU time, three runs a case. "Slow frames" are the 95th percentile of the passes' sum per frame, from `frames.csv`, as GI-D reads it. The laptop ran warmer through the day than in the morning's G1–G6 records, so each comparison below is between runs of the same batch.

**What the probe update's time is.** With the update count overridden for a test, the pass costs 0.44–0.49 ms at 64, 256 and 512 probes a frame in the showcase scenes, 0.58–1.06 ms at 1,024 and 1.59–1.71 ms at 2,048. Up to about 512, all groups fit on the GPU at once, so the pass lasts as long as its slowest ray. Without any walk the pass takes 0.05 ms; without the walk toward the sun at a hit it loses 0.23 ms in Overlook and 0.08 in Hall; without the walks toward local lights, 0.08 in Hall; as a cone, 0.08–0.15. The time is the voxel walks, a voxel at a time. So T3's budget by count cannot lower the cost below that floor, and medium's half count saved nothing.

**Two changes (abdc8b3):**

- **Fills bounded per frame (`VoxelFillParts`).** With every object moving, each frame refilled a whole voxel level, from 0.45 ms (the finest) to 1.08 ms (the coarsest, which covers most objects). At medium a change reaching more than a quarter of a level is now filled a slab a frame across its box, along the ground first; later changes wait for the next sweep. In the moving field medium's voxel pass is 0.34 / 0.45 ms (typical / slow) against 0.62 / 1.08. Moving objects reach the copy over 16 frames instead of 4, about 0.2 s there. High keeps whole fills.
- **Empty blocks skipped.** Each level keeps one word per 4 × 4 × 4 voxels, marked atomically by the surface that first covers a voxel and cleared with the fill's box, which now covers whole blocks (the levels' 8-voxel steps keep blocks on the world grid). The walk crosses an empty block in one step. At medium the probe update falls from 0.46 to 0.24–0.27 ms in Overlook and from 0.68–0.80 to 0.59–0.60 ms in the field; Hall's walls fill most blocks (0.42 → 0.39). Checked by capturing Hall's reflection and indirect light views with skipping, with the plain walk (the shader edited live), and again with each: skipping differs from the plain walk no more than two captures of the same walk differ (0.50–0.53 mean difference in 255 for indirect light, 1.43–1.60 for reflections). Both builds, CPU tests, the live check with all fifteen views and its validated runs pass.

**First reading against GI-D and GI-F** (ms, slow frames, typical in brackets; other programs open on the desktop, which section "Other programs on the GPU" below shows matters):

| Budget | Overlook | Hall | 50k field, every object moving |
| --- | --- | --- | --- |
| High, diffuse ≤ 2.0 | 0.79–0.93 (0.43–0.45) | 1.03–1.09 (0.62–0.66) | 1.65–1.97 (1.12–1.31) |
| High, reflections ≤ 1.0 | **1.02–1.09** (0.61–0.63) | **1.28–1.40** (0.85–0.91) | 0.62–0.76 (0.55–0.56) |
| Medium, diffuse ≤ 1.0 | 0.43–0.67 (0.33–0.52) | 0.83–0.86 (0.52–0.54) | **1.32–1.35** (0.98–1.01) |
| Medium, reflections ≤ 0.5 | 0.19–0.20 (0.17–0.18) | **0.62–0.65** (0.25–0.26) | 0.22 (0.19) |
| High, whole frame ≤ 16.6 | 6.13–6.86 | 7.22–8.20 | 12.61–12.96 |

Every typical frame is inside its budget. Four slow-frame readings are not: the reflections in Hall at both tiers and in Overlook at high, and medium's diffuse GI in the moving field.

**Same build, GI off and on** (`Benchmark3D.py --gi`, added for this step; GI off keeps the voxel copy): the field runs at 77 FPS with GI against 88–90 without, 12.2–12.9 against 10.5–11.1 ms typical; Overlook 5.9–6.5 against 4.7–5.2 ms, Hall 7.4–7.7 against 5.7–5.9 ms (one batch, the laptop warm).

**Two open questions from earlier steps, answered:**

- **The field's Lights pass (G5's +0.3 ms) is not GI.** The same build with GI off reads 0.54 ms in one run and 0.22–0.23 in the others; with GI on it reads 0.22–0.26. It switches between two speeds whatever GI does.
- **Every third frame is slower in Hall, before GI too.** Before GI, Hall's Scene pass averages 3.29 ms on one frame in three against 2.67–3.05 on the others; with GI the reflections average 1.16 against 0.86–0.89 on the same phase, and Probes and Scene with them. Three frames at about 124 FPS span four refreshes of the 165 Hz display, which points at work outside the engine landing on the GPU at a fixed time; small passes show it too (Probe light, 0.08–0.13 ms of work, reads 0.36–0.49 ms on slow frames). It explains part of the reflections' slow frames, not all: their fast phases alone still reach 1.30–1.36 ms in Hall at high.

**Tried and dropped:** holding the probe update's closing barrier until the first pass that reads the maps, so the depth pass could run during the trace. The update and the frame's total did not change in timed runs.

**Owner decision (2026-12-12):** fix medium's diffuse GI in the moving field; accept the reflections' slow frames as measured (GI-F: a smaller cost is welcome, but no extra work goes into shrinking it).

**Medium in the moving field: what else was tried.** Each was timed against the unchanged code in the same batch, three runs a case, and dropped:

- **Smaller fill shares** (an eighth and a sixteenth of a level a frame instead of a quarter): the slow frames did not move. The voxel pass is not what makes them.
- **Probes taken a column at a time** instead of a row of a height layer at a time, so every frame's updates hold every height: the update's typical frame rose from 0.60 to 0.75 ms. Probes updated together in a row walk the same voxels and share the GPU's caches; a column spreads them apart.
- **Shorter rays (32 m), cone rays, no sun walk at a hit:** none reliably below the unchanged code's slow frames; the cone saved about 0.1 ms, a softer look.
- **The same ray rotation every frame, and a cap on each ray's fine steps** (further walks continue in the next coarser level): the slow frames stayed. They do not come from the rays' directions or lengths.

The unchanged code's slow frames themselves ranged from 1.28 to 1.71 ms between batches, more than any variant saved. On the slow frames only the probe update is slower; every other pass runs at its usual speed.

**Other programs on the GPU (Nsight Systems).** Windows' own GPU trace cannot answer this: with hardware-accelerated GPU scheduling (on, as is Windows' default here) it logs when the engine's work is queued and finished, not when it starts. NVIDIA Nsight Systems 2026.6.1 (installed 2026-12-19 with the owner's yes) reads the GPU's own context switches. One medium-field run with Chrome, Discord and the desktop compositor (dwm) open, 490 frames, lined up with the benchmark's per-pass times exactly (correlation 1.000):

| Frames | Another program on the GPU during the probe update |
| --- | --- |
| The 26 slowest (95th percentile) | 20 |
| The other 464 | 4 |

Chrome's GPU process held the GPU for 52 ms of the 12-second run, dwm 46 ms, Discord 7 ms. Each visit takes 0.1–0.2 ms, yet the update comes out 0.4–0.7 ms slower: switching out a compute pass with about 16,000 threads in flight saves and restores them, and the caches are cold afterwards (inferred from the timings; the trace shows the switches, not the save and restore). This is also the work landing on the GPU at a fixed time behind Hall's every-third-frame phase above. Measurements of GI's budgets are taken with other GPU-using programs closed from here on; dwm stays, as it does for players.

**On a quiet desktop (2026-12-19), the G7 result** (Chrome, Discord and Steam closed; ms, slow frames, typical in brackets):

| Budget | Overlook | Hall | 50k field, every object moving |
| --- | --- | --- | --- |
| High, diffuse ≤ 2.0 | 0.76–0.78 (0.41–0.43) | 0.90–1.01 (0.55–0.61) | 1.50–1.51 (1.10–1.13) |
| High, reflections ≤ 1.0 | 0.99 (0.58–0.60) | **1.16–1.21** (0.80–0.83) | 0.61–0.68 (0.54–0.56) |
| Medium, diffuse ≤ 1.0 | 0.60 (0.33–0.57) | 0.82 (0.49–0.52) | **1.17–1.19** (0.96–0.98) |
| Medium, reflections ≤ 0.5 | 0.19–0.43 (0.17) | **0.61–0.62** (0.25–0.26) | 0.21–0.22 (0.19) |
| High, whole frame ≤ 16.6 | 5.67–6.07 | 6.69–6.85 | 11.93–12.18 |

The field runs at 82–85 FPS at high and 94–96 FPS at medium. Every typical frame is inside its budget. Of the slow frames, Hall's reflections at both tiers stay over (accepted above), and so does medium's diffuse GI in the moving field, by 0.17–0.19 ms. That remainder is GI's own: the probe update runs a 16-frame cycle (its share of the finest grid; 4 frames cost 0.36–0.43 ms, 12 cost about 0.6) and the voxel sweep another (four levels' slabs, 0.25–0.42 ms), and on the 4 frames where both are at their costly point the passes sum to 1.08–1.11 ms. Keeping the two apart would depend on which probes are near the ground, which moves with the camera, so it was not built.

**Owner decision (2026-12-19):** accept medium's slow frames in the moving 50k field as measured: typical frames inside 1.0 ms, slow frames 0.17–0.19 ms over, in the worst case of every object moving every frame. G7 is complete; G8 follows.

### G8 — The exit check (from 2026-12-19, Windows)

**The test room.** `SamplesTool create-test-room` writes `Levels/TestRoom.ravenscene`: two closed 5 m rooms with 0.25 m walls, floor and roof under a midday sun. The west room has a 1500 lm lamp; the east room, where the camera stands, has only a glowing green panel (`Materials/Glow.ravenmaterial`, 150 cd/m²). The camera's exposure is EV 7, a brightly lit interior (`docs/LightingGuide.md`). With the lamp off (L) and the panel's `emissive-luminance` set to 0, the east room must be black: any light there came through a wall. J moves the local lights 1 m (Shift+J back), and `scripts/Benchmark3D.py gi-edits` times how fast GI follows each kind of edit.

**The leak, and its fix (2026-12-20).** As built through G7, the closed room was lit by the daylight outside: its indirect light averaged 201 of 255 with every light inside off, with bright spots on a 1 m grid on the floor and ceiling. Two causes, both promised in section 10 and never built:
- *Probes inside geometry.* Probes sit at whole metres, and a surface on a whole metre (the floor's top at 0 m, the roof's underside at 3 m) puts the probe inside a covered voxel. Every ray then starts inside the wall and comes back with meaningless light. Now the probe trace marks such a probe (its own voxel, in the finest level holding it, is covered), skips its rays' lighting, and the blend writes it switched off at once: a mean square distance below zero (`RavenProbeOffMoments`), which no traced distances give; one that comes back on starts its maps afresh. Readers leave a switched-off probe out and share its part among the cascade's other probes; only where all eight are off does the coarser cascade take over. (Replaced on 2026-12-29 by GI-G steps 1 and 2: the tracer contract's Inside flag, the touching rule and the placement image's off mark.)
- *Hidden probes still counted.* A probe whose distance map says the point is hidden kept at least 5% of its weight, which a thin wall's many hidden probes add up past. Now the weight has no floor, and below 0.2 it falls off with its cube, as DDGI's does.

The empty-block skip (G7) was suspected too, from live shader edits whose readings came before the probes settled: a shader reload keeps the probes' history. A CPU copy of the walk gave the same hits with and without the skip on 200,000 rays, including probes on voxel faces, so it was left unchanged.

One run checked the fix, each reading taken once two captures 3 s apart agreed: the test room with its lights off averages 0.0 (from 201.5); moved 0.5 m on every axis, so no surface lies on a probe plane, 2.5 (from 152.9), all of it a thin bright line along the wall bases; with the panel on, its green bounce lights the walls and floor. Hall and Overlook look the same (3.3% and 1.5% of pixels change by more than 2 of 255). The change adds no GPU work (a probe inside geometry now skips its rays' lighting), so its cost was not measured.

What remains: the seam along the wall bases of the moved room. Its light comes from probes under the 0.25 m ground slab, which has open sky beneath it: their distance maps mix the slab's underside with rays that leave under it, and Chebyshev's bound lets the point through. Moving probes out of walls and away from surfaces (section 10) is the answer for it.

**Owner decision (2026-12-20):** record the seam as a known limit and finish G8 first. It shows only where a thin floor has open sky or a lit space beneath it, as an upper storey above a lit room would; the test room as designed passes. Probe relocation waits until a scene needs it.

**How fast GI follows an edit (measurement 4, 2026-12-20).** `Benchmark3D.py gi-edits`, one run of each edit at 1280 × 720, high, the indirect light view, read as in G6. Frames are counted from the one in which the engine applied the edit, read from its log: the screenshot layer saves each frame about 20 frames after queuing it, so the script's first count, from the last saved frame, had read 18–28 frames of that delay as GI's. The count is good to about two frames.

| Edit | Change in the image (of 255) | First shown | Within 10% of settled |
| --- | --- | --- | --- |
| Hall: every torch off (L) | 4.0 | 2 frames | 4 frames |
| Hall: the torches moved 1 m (J) | 0.86 | 8 frames | 32 frames |
| Overlook: the sun turned 30 degrees (K) | 0.74 | 0 frames | 34 frames |
| Test room: the green panel's light off (file saved) | 84.7 | 4 frames | 40 frames |

GI shows every edit within 8 frames and comes within 10% of its settled look within 40: 0.67 s at the 60 FPS floor, inside section 8's second. Capturing every second frame slows these runs, but the probes update once a frame, so the counts hold at any frame rate. Why 30–40 frames: at high, half of the 512 updates a frame go to the finest cascade's 2,048 probes and the rest to the coarser two, in turn, so a probe is updated every 8 or 16 frames, and changed probes are not taken first (T3's ordering, not built). A reset probe's first update replaces its light, but the light bounced between surfaces comes from the probes' previous light, so it takes a few updates to settle. Switching the torches off leaves little to bounce, so it settles at once.

**A local light's shadow let it through the wall (found and fixed 2026-12-20).** The settled test room with the west lamp on showed the lamp's light in the east room: a band of floor and ceiling along the shared wall and the north wall's first 2 m, 10.8 of 255 on average with the panel off. GI's own light there read 0.0, so it was the lamp's direct light past its shadow. Only the cube face looking at the wall (+X) shadowed; in the other five the wall reaches behind the light. Shadow casters draw with depth clamp (T8), which also switches off clipping at the near plane, and triangles reaching behind the light were drawn in the wrong texels on this GPU. A build without depth clamp left the east room dark (1.5, no lamp colour). The fix keeps the clamp for the sun's cascades and gives local lights' tiles their near-plane clip back as a clip distance (`Shadow.vert.hlsl`, and `Color.vert.hlsl` for materials with a vertex offset), which makes `shaderClipDistance` a required device feature. With it the east room reads 0.0 with the lamp on. Of the ten reference scenes only Hall changed: the walls behind its torch pillars are now in their shadow, as V6b meant them to be. Not yet checked on the Mac.

**Captures and validation (checklist 5, 2026-12-20).** `Compare-Captures.py` took new frame-0 references of the nine M8 reference scenes and the test room (`out/captures/g8-reference`, after the shadow fix); a second capture stays within the image tolerance (2 of 255 at most, in under 0.6% of pixels), where M8's repeated exactly; the cause was not looked into. Frame 0 shows GI before any probe has traced, so the closed test room is nearly white there (lit by the sky as without GI) and its frame-0 image guards only against crashes and other changes. The owner's look review uses settled images, each taken once two captures 3 s apart agreed, in runs under validation with synchronization checks: all ten clean. Review sheets, M8's references against GI settled, are in `out/captures/g8-review` (`sheet-1.png`, `sheet-2.png`, and `shadow-fix.png` for the fix above).

**CPU preparation in the 50k field (measurement 5, 2026-12-20).** `Benchmark3D.py scale --meshes 50000 --layout field --animation all --lights 256 --shadowed 256`, high, 2560 × 1440, three 8 s runs per build, on a quiet desktop (no browser, chat or game client open). A first run of this branch alone, uncapped at 87–88 FPS, read 3.10–3.12 ms typical and 3.46–3.61 ms on slow frames, above V10's 2.64 / 3.05 ms and, on two runs' slow frames, above the 3.5 ms budget. As G2 found, a build's frame rate moves these readings, so the comparison runs both builds at the same pace (`--max-fps 75`; both drew 69–70 FPS) against the commit before G1 (`63fbdb4`, M9's tip):

| Build | Typical (ms) | Slow frames (ms) | Record and submit, typical / slow | Of which the upload copy |
| --- | --- | --- | --- | --- |
| Before GI (`63fbdb4`) | 2.55–2.60 | 2.87–2.90 | 0.56 / 0.70 | 0.33 / 0.46 |
| With GI (this branch) | 2.77–2.85 | 3.14–3.16 | 0.74 / 0.91 | 0.38 / 0.52 |

GI adds 0.2–0.3 ms, nearly all of it in recording GI's passes and their uploads; transforms and scene gathering are unchanged (0.89–0.90 / 1.05–1.09 and 1.55–1.57 / 1.81–1.83 ms). Game code read 0.07 ms higher, which GI does not touch. Both builds stay inside the 3.5 ms budget at the same pace; measurement 5's "no regression" is not met.

**Owner decision (2026-12-20):** accept GI's 0.2–0.3 ms of CPU preparation in the 50k field for now.

**Where G8 stands (2026-12-20, Windows).** Measurements 1–3 (G7), 4 and 5 are recorded; checklist items 2 (measurement 4), 5 (captures and validation; the owner's look at the sheets pending) and 6 (the Lighting guide) are done, and item 3's test room passes for GI and local lights. Still open: the owner's look review of the sheets with checklist item 1, the hand check of an RTS-height pan for crawl (item 3), and the Mac's guard (measurement 6), which needs the Mac.

**On the Mac (2026-12-20, `master` at `744ef55`).** M1 Pro, KosmicKrisp, Release unless marked, 2560 × 1440 in a window without vsync (the display is 4K again), TAA with sharpening 0.5. Frame rates only: the driver's timestamps around compute passes are not usable (section 9). Every comparison below was run in one session, builds alternating.

- **Built and checked:** Debug and Release, CPU and GPU tests 14/14 in both, the platform check, and `Test-Live3D.py macos-debug` with both validated runs. Both of the Mac's drivers report `shaderClipDistance`, so the shadow fix's new required feature keeps the M1 Pro.
- **The test room** (settled captures at 1280 × 720, high, each taken once two captures 3 s apart agreed), mean of 255:

| View | Lamp and panel on | Lamp off, panel on | Both off | Lamp on, panel off |
| --- | --- | --- | --- | --- |
| Indirect light | 9.0 (green, the panel's bounce) | 8.8 | 0.0 | 0.0 |
| Shaded | 14.2 | — | 0.0 | 0.0 |

  No light comes through the walls, from the sky or from the west lamp, as on Windows.
- **Measurement 6, the Mac's guard: missed, as at every step since G5.** Section 9's floors no longer apply as written: the build before GI (`63fbdb4`) runs faster today than in section 9 (Overlook 67.4–67.7 FPS against 62.8, Hall 53.0 against 49.3), so the guard is read against that build in the same session:

| Scene | Before GI | `master`, GI off | `master`, GI on | GI on against before GI | GI's share of the frame |
| --- | --- | --- | --- | --- | --- |
| Overlook | 67.4–67.7 FPS, 14.8 ms | 61.8–62.1 FPS, 16.2 ms | 40.8–40.9 FPS, 24.5 ms | 60% (guard 85%) | 40%, 9.7 ms (guard 20%) |
| Hall | 53.0 FPS, 18.9 ms | 45.6–46.0 FPS, 21.8 ms | 33.8–34.1 FPS, 29.5 ms | 64% | 36%, 10.6 ms |

  Following the owner's rule (G4), no tier is lowered for the M1 Pro: these are the Mac's limit. Of GI's 9.7 and 10.6 ms, 8.3 and 7.7 ms go when `--gi off` turns GI's passes off; the other 1.4 and 2.9 ms stay, which the next item traces.
- **GI's code costs the Mac with GI off.** At low, where no build has GI, `master` runs Overlook at 72.9–73.2 FPS against 79.6 before GI (1.1 ms) and Hall at 62.0 against 73.1 (2.4 ms). The same commits built in turn, low, two trials each:

| Build | Overlook FPS | Hall FPS |
| --- | --- | --- |
| Before GI, G1, G2 | 79.2–79.8 | 72.5–73.1 |
| G3 and G4 (`40522af`) | 73.3–74.1 | 69.9–70.1 |
| G5 (`0386369`), G6, the leak fix (`74f47e5`) | 69.0–69.3 | 61.8–62.5 |
| `master` (the near-plane clip, `b91bd66`) | 72.9–73.2 | 62.0 |
| G5 with G4's `Material.hlsli` | 73.8–74.1 | 69.9 |

  The cost is in the scene shader, not in the passes: G5 with G4's `Material.hlsli` runs as G4 did. With GI off, the probe-light and reflection passes record nothing and the shader skips its GI reads by branches on the frame data, but the code is still compiled into every lit material, which Apple's GPUs pay for in a shader this heavy. Variants of `master`'s shader, low, two trials each:

| `master`'s scene shader with… | Overlook FPS | Hall FPS |
| --- | --- | --- |
| No change | 72.9–73.2 | 62.0 |
| The reflections pass's read of the last frame removed | 73.1–73.2 | 62.0 |
| The local lights shaded after the sky, as before G5 | 73.2–73.6 | 62.9 |
| `NonUniformResourceIndex` back on the reduced images' reads | 73.1–73.4 | 62.0 |
| The GI reads compiled out | 80.4–80.8 | 65.4 |
| …and the roughness written to alpha removed | 80.7–81.0 | 65.7 |
| …and the local lights shaded after the sky | 79.7–80.0 | 64.9–65.1 |
| The GI reads and the debug views (`RavenFrameData.Debug`) compiled out | 82.2–82.8 | 67.9–68.0 |

  Compiling out what a frame cannot use gives Overlook all of its 1.1 ms back and more (the debug views were in the shader before GI too), and Hall 1.5 of its 2.4 ms. Hall's last 0.9 ms (68.0 against 73.1 FPS) is still in G5's `Material.hlsli` and was not pinned to one line; none of the single changes above moves it, which points at the compiler's register use in Hall's heavier shading rather than at any one read. The fix, built next: specialization constants, so the driver drops the branches a pipeline cannot take.
- **The fix: three shaded variants (2026-12-20, `gi-mac-g8`).** Lit materials' fragment programs have two more specialization constants (`Raven/Material.hlsli`): 3, whether they read GI's images (the probes' light and the reflections), and 4, whether they read the debug view. Both are set by default, so a pipeline that does not clear them works as before. The engine's shaded and cut-out pipelines and every material shader's are built in three variants (`VulkanFrameRenderer::ShadedVariant`):
  - **Debug views:** both constants set, for the debug views' frames.
  - **GI:** without the debug views, for the frames the probes light.
  - **Sky:** neither, for the frames the sky lights alone: low and medium without a GI view, `--gi off`, and the view without GI.

  The scene pass picks the variant each frame from the view and the tier, so a view or tier change needs no new pipeline. The unlit, normals and overdraw pipelines are unchanged. Measured in one session, builds alternating, two or three trials each, frames per second:

| Tier and GI | Scene | Before GI | `master` | The fix |
| --- | --- | --- | --- | --- |
| Low | Overlook | 79.2–79.9 | 73.1–73.4 | 82.7–82.8 |
| Low | Hall | 73.1–73.3 | 62.0 | 68.6 |
| High, GI off | Overlook | 67.2–67.5 | 62.0–62.1 | 68.9–69.1 |
| High, GI off | Hall | 53.0 | 45.7–46.0 | 49.4–49.5 |
| High, GI on | Overlook | — | 40.8–41.0 | 41.3 |
| High, GI on | Hall | — | 34.0 | 34.3–34.4 |

  - **Overlook:** with GI off, the fix runs faster than the build before GI, by 0.5 ms at low and 0.4 ms at high. The debug views' branches are older than GI, and they go too.
  - **Hall:** gets back 1.5 of its 2.4 ms at low and 1.6 of its 2.9 ms at high with GI off. The remaining 0.9 and 1.4 ms are the part not pinned to one line above.
  - **With GI on:** the debug views' branches going is worth 0.2–0.3 ms. The guard stays missed: 61% and 65% of the build before GI, with GI's share 39% (9.4 ms) and 35% (10.2 ms).
  - **The images:** every view was captured settled, without anti-aliasing, in `master`, in the fix and in `master` again, then compared pixel by pixel. The shaded, without-GI, shadow-cascade, ambient-occlusion, roughness, metallic, unlit and normals views match `master` exactly, or within `master`'s own difference between two runs (largest mean difference 0.03 of 255). The reflection and indirect views differ by up to 0.64 of 255, which is within their own noise: in every build, two captures 3 s apart differ by 0.64–0.71, and the image means agree within 0.06.
  - **The cost: every shaded pipeline is built three times.**
    - **Startup:** Hall's first frame comes 1.4 s after launch, against 1.2 s before (Release, three runs each, the same with the driver's shader cache on or off).
    - **Material shader reloads:** built on the main thread, the three pipelines stalled the frame that built them: 143–147 ms with the driver's cache warm, against 54–55 ms in the last run before the fix, and 1.36 s the first time new code met a cold cache. So a reload now builds them on a worker, as the lit pipelines already were, and the last good pipelines draw until the new ones are ready (`VulkanContext.cpp`, `UpdateMaterialPipelines`). A material's first pipelines, and pipelines for new attachment formats, are still built at once, so no frame draws a material with the engine's shader or for other attachments. With that, a material shader reload's longest frame is 24.7–25.1 ms, a reload reaches the screen in 692 ms (683 ms before the fix), and the live test passes.
  - **Not measured:** the fix on Windows, which has not checked whether its GPU pays for the unused branches as Apple's does.
- **The pan (item 3), by script:** Overlook, high, Shift+D at 32 m/s for 2.5 s, every second frame captured, each frame after the pan against the settled frame of the same TAA phase, mean of 255:

| Frames after the pan | 2 | 10 | 20 | 40 | 80 | 158 |
| --- | --- | --- | --- | --- | --- | --- |
| GI on | 0.43 | 0.21 | 0.11 | 0.07 | 0.06 | 0.05 |
| GI off | 0.34 | 0.14 | 0.06 | 0.01 | 0.01 | 0.01 |

  Most of the difference is TAA's history after the move, which GI off shows too; GI adds 0.1 of 255 at first and 0.05 that fades over a few seconds, the newly entered probes converging, as at G5b (0.2 to 0.5). The difference images show only TAA's edges. Whether it crawls to the eye stays the owner's hand check.

**Where G8 stands (2026-12-20, with the Mac).** Measurement 6 is recorded and missed (the Mac's limit), and the pan is measured. The shaded variants give back GI's cost with GI off in Overlook, and most of it in Hall. Open:
- the owner's look review of the sheets with checklist item 1;
- the owner's hand check of the pan;
- ~~Windows' measurement of the shaded variants~~, done 2026-12-25 (below).

The owner's decisions (2026-12-20): commit the shaded variants now, and accept Hall's remaining 0.9 ms at low as the Mac's limit. The longer reload stall the variants brought was then removed by building material shaders' rebuilds on a worker (above).

**Merged into `master` (2026-12-25).** The owner's decision, "Merge gi-mac-g8 into master and delete the branch", replaces the one of 2026-12-20: the Mac is the platform in use, so the variants no longer wait for Windows' measurement (made the same day, below). Measured again after the merge on the M1 Pro (Release, 2560 × 1440 without vsync, TAA), `master` at `3878405` and the merge alternating, two trials each, frames per second:

| Tier and GI | Scene | `master` | Merged |
| --- | --- | --- | --- |
| Low | Overlook | 73.4–74.1 | 81.9–83.1 |
| Low | Hall | 63.2–64.5 | 68.8–70.3 |
| High, GI off | Overlook | 63.0 | 70.2–70.3 |
| High, GI off | Hall | 47.5–51.2 | 50.5–51.0 |
| High, GI on | Overlook | 39.1 | 39.6 |
| High, GI on | Hall | 33.6 | 34.0–34.1 |

Hall at high with GI off is inside `master`'s own spread this time.

- **Checked:** CPU and GPU tests 17 of 17 and `Test-Live3D.py` in Debug and Release, with the validated TAA and SMAA runs, and `Test-Editor.py` in Release. Material shader reloads no longer hold a frame for 45–55 ms.
- **A cost the first record missed: code the driver has never compiled.** The times above were read with the driver's cache warm, but an edit is usually new code. With a constant never used before, three edits each, an edit of `Raven/Material.hlsli` reaches the screen in 3.2–3.3 s against `master`'s 1.4–1.8 s: its lit pipelines take 2.7–2.8 s to build against 1.0 s, one after the other on the worker. A material shader's take 1.4 s against 0.4–0.5 s, which `master` spent on the main thread and the merge does not. Frames keep drawing with the last good pipelines meanwhile. A material's first pipelines are still built on the main thread, so a level with a material shader new to the machine waits about 1.1 s for each, once. Building the variants at the same time would shorten all of these; not done.
- **On Windows (2026-12-25).** At low, the variants take 0.05-0.1 ms off the scene pass in Hall and Overlook; at high there is no difference. A lit fragment shader edit shows in 434-450 ms once warm, over its 300 ms target ([HotReloadDesign.md](HotReloadDesign.md)); DXC compiles the shader as fast with the variants as without (198 against 199 ms), so they are not the cause. Vertex and compute edits stay inside it (250-273 and 202-235 ms).

### The reflections' start (2026-12-21, macOS)

**The flicker.** The Physics scene's floor flickered in its shadows, fast and region-wide, in bands a few pixels to many wide; noticed by the owner with the Knight added, but the scene without it flickered the same. Measured paused in a close view of the ramp's shadow, its darkest part read 18.3 of 255 for three frames and 14.5 for the next five, repeating every eight frames: TAA's jitter cycle (V-C). It stopped with GI off, with SMAA instead of TAA (no jitter), and with the reflections pass writing a constant; it stayed with the probe light pass writing a constant, with the normal forced upright in either pass, and with the moving objects paused.

**The cause.** The floor's top lies at 0 m, on a voxel boundary, and a face on a boundary also covers the voxel above it (as G8 found for probes). Each reflection ray started one voxel along its surface's normal, which put the start exactly on that covered voxel's top face. The surface is rebuilt from the jittered depth, and its rounding, far below a millimetre, set the start inside the voxel in some of TAA's positions, where the ray hit the floor at once and brought back its dark colour, and outside in others, where it went on to the sky and the ramp. The rounding falls either way in bands across the floor, and a whole band changes together, so TAA's neighbourhood clip keeps each frame's value instead of averaging it. It shows most in shadow, where the reflection is much of the light.

**The fix.** A ray now starts a voxel and a half along the normal (`Reflections.comp.hlsl`), in the middle of the voxel in front of its surface's, never on a face: a surface at any height covers at most the voxel it lies in and, on a boundary, the one above, and the start clears both by half a voxel. Starting at 1.25 voxels already stopped the flicker. The cost is reflections of what lies within 0.375 m of a surface instead of 0.25 m, which the 0.25 m voxels blur anyway; the pass does the same work. *(2026-12-22: it also widened a leak where another surface lies closer than the start; see "The reflections' contacts" below.)*

**Checked on the Mac** (M1 Pro, Release, 2560 × 1440, high unless named, TAA, 48 frames paused at frame 900, the old start and the new in back-to-back builds). "Cycle" counts the pixels whose mean over each of the eight jitter positions spans more than 2 of 255; folding the same frames on a period of seven instead, which no jitter follows, gives the random noise for comparison.

| View | Old start | New start | GI off |
| --- | --- | --- | --- |
| Physics, the ramp's shadow, darkest part | 18.3 ↔ 14.5 | 18.4 every frame | 28.3 every frame |
| Physics, the ramp's shadow: cycle | 2.77% | 0.48% | 0.33% |
| Physics, the default camera: cycle | 4.52% | 1.80% | 1.39% |
| The same at medium | 4.98% | 2.28% | — |
| The same with SMAA | 0.61% | 0.65% | — |
| Overlook: cycle | 3.07% | 2.68% | — |
| Hall: cycle | 15.31% | 14.90% | 13.35% |

What remains above GI off is edges, mostly of moving objects that paused in other poses in each run, and the reflections' random turn; no floor region is left. Hall's floor changed together by up to 0.89 of 255 per region with the old start and by at most 0.11 with the new, as with GI off; Hall's high count in every build is its textures under TAA's cycle. The test room's floor patch under the green panel is that noise, not the cycle.

The settled look changes where floors lie on whole metres: their rays no longer stop in their own voxel, so they reflect a little more of the room (on average 0.41 of 255 in the Physics scene's default view, 0.45 in Hall, 0.13 in Overlook and 0.59 in the test room, whose floor now shows the green panel's reflection; average brightness moves by 0.4 at most). The closed test room with every light off (G8) is identical with either start: every reflection ray there hits a surface, and every surface is dark (a build that drew rays without a hit bright green showed none). It reads 0.15 of 255 on the Mac in both, not the 0.0 recorded on Windows, a faint light of about 1 of 255 on its east wall and floor that this change does not touch and that was not looked into.

CPU tests pass 15 of 15 in Debug and Release, and `Test-Live3D.py` passes in both, with its validated TAA and SMAA runs. Not yet checked: the Windows build, and a look at the scene on screen.

### The reflections' contacts (2026-12-22, macOS)

**The report.** After the start's fix the owner saw "a weirdly bright region where the slope meets the floor" in the Physics scene, and stains or stripes in the ramp's shadow. Averaged over 48 frames, the floor under the ramp's low end showed a pale patch with straight, stepped edges that GI off does not have; it was there with the old start of one voxel, larger with a voxel and a half, and a slab at three.

**The cause.** Under the ramp the floor and the ramp's underside are closer together than the start. A ray from the floor began inside the ramp, or past it, so the walk's first voxel was the ramp's own, and the previous frame's image lit that hit with what the view shows there, the ramp's sunlit top; where the start cleared the ramp, the ray saw the sky. The skipped stretch, which the start needs so that rays do not hit their own surface, hid the surface across it.

**The fix** (owner's decision (a), "Keep the approved screen-depth check (a)"). Before the walk, `ContactAlong` checks that stretch against the depth prepass, at three points along the ray up to where it is a voxel and a half above its surface, and at the walk's start, as Lumen traces the screen before its world. A point is blocked where the view shows a surface in front of it by more than a tenth of a voxel and less than two. A blocked ray is not walked: where the surface the view shows there faces the ray (a wall beside a floor), the ray takes that surface's light from the previous frame's image; otherwise, the back of what the view shows (the ramp's underside), it takes the probes' light at that point. The steps interpolate the stretch's two ends in clip space, and a point whose depth is not nearer than its own stops after one read.

**Checked on the Mac** (M1 Pro, Release, high, TAA; images at 2560 × 1440, 48 frames from frame 900, in a clean checkout of 93585c3). Under the ramp's foot, beside the moving capsule's path, the 48-frame mean reads 72.5 of 255 with GI off, 70.9 with the old start, 80.7 with the committed start and 67.5 with the check: the patch and its stepped edges are gone. The eight-frame cycle (section 11, "The reflections' start") is unchanged: 3.07% of pixels with the start alone and 3.04% with the check over the whole view, 9.80% and 9.06% in the ramp's area, the rest being moving objects. Floors beside walls and benches now reflect those surfaces' foot instead of the room beyond. The moving objects follow other paths in each run, so single runs differ where they pass.

**The cost.** The Mac cannot time the pass (section 9), so it was read from the frame time of Benchmark3D's showcase run (3840 × 2160, FIFO), the committed shader and this one alternating, two or three runs each; an identical copy of the committed shader read within 0.05 ms of it.

| Scene | Committed | With the check | Added |
| --- | --- | --- | --- |
| Hall | 60.7 ms | 62.8 ms | 2.1 ms |
| Overlook | 45.4 ms | 48.2 ms | 2.8 ms |
| Physics | 20.6 ms | 21.6 ms | 1.0 ms |

At section 9's factor of four this is about 0.25–0.7 ms on the laptop, against GI-F's 1.0 ms for the reflections; G7's numbers on Windows decide. Cheaper forms were measured and not kept: two depth points instead of three, all reads issued at once, the check only on rays that missed or hit where they started, and a blocked ray walked for no distance, each 0.8–2.6 ms; dropping the facing test and taking the probes' light at the walk's start darkened the patch below GI off. The check compiled in but never run costs 0.1 ms, so the time is the reads and what follows them, not the code's size. A one-line alternative, a hit where the walk starts taking the voxel's light instead of the image's, removed the same patch for 0.1–0.5 ms but leaves surfaces thinner than the start unseen; the owner kept (a).

CPU tests pass 16 of 16 in Release, and `Test-Live3D.py` passes with its validated TAA and SMAA runs. Not yet checked: the Windows build and its time, Debug, and the owner's look on screen.

### Loading light, the level line and the probes' patches (2026-12-25, Windows)

**The report.** The owner saw vivid artifacts with GI on in many places on the Mac. Five reproduced on the laptop, so they are not the Mac driver's.

| Artifact | Cause | Fix |
| --- | --- | --- |
| Closed interiors start flooded with daylight and fade over hundreds of frames | On the probes' first pass, an indoor wall finds only probes behind it; the lookup divides by their tiny weights, so they give their full light, and each later update keeps 90% of it | A probe's first update takes no bounced light, and its second replaces it (`ProbeTrace.comp.hlsl`, `RavenProbeKeep`) |
| A dark line across floors | A reflection ray that leaves the 0.25 m level near its start meets a 0.5 m voxel holding the floor it left | Near its start, the walk skips larger voxels that the surface's own plane passes through (`RavenTraceVoxelCone`) |
| Pale smudges on floors | A ray meeting an object's side took the light the previous image shows on its lit top | `SeenLight` needs the surface it reads to face the ray |
| Flickering specks near lamps | One ray a texel rarely hits a lamp thousands of times brighter than its surroundings | A ray's light is held to 4 times the exposed white |
| Blocky patches on a 1 m grid | Where a probe's rays all go about as far, Chebyshev's bound falls off within centimetres | The distances' variance is at least a tenth of the spacing, squared |

**Measured** (Release, high, TAA). The test room with every light off reaches 0 of 255 within 50 frames instead of about 1,100, and stays at 0.0 settled; moved 0.5 m on every axis, its known seam (G8) falls from 2.50 to 1.47. The Physics scene's line was up to 45 of 255 darker than its surroundings and is at most 8. In Hall, pixels changing by more than 20 of 255 over 32 frames fall from 0.41% to 0.08% (0.05% with GI off). Together the fixes cost 0.1-0.2 ms of GPU time in Hall, whose Reflections pass goes from 0.87-0.89 to 0.95 ms (GI-F: 1.0).

**Limits.** The level line's fix can miss a wall's foot within a few voxels of a level's edge; no new light showed in the test room or Hall. The brightness limit dims mirror-like reflections of lamps. Reflections stay grainy on some surfaces, which one ray a texel and TAA cannot settle: that needs a denoiser. A few single bright pixels remain in the test room's corner. Not checked: the Mac, and a moving camera.

**The reflections' contacts on Windows.** With the depth check, the Reflections pass takes 0.86-0.92 ms in Hall and 0.68-0.72 ms in Overlook, inside GI-F's 1.0 ms.

### The showcase scenes today (2026-12-27, Windows)

High, 2560 × 1440, GI on, two 10 s runs each, after Crowds and with programs open on the desktop: Overlook 128–132 FPS with the GPU at 5.6–5.9 ms typical and 6.3–6.9 on slow frames; Hall 112–117 FPS at 6.9–7.2 and 8.0–8.6. Every frame stays far inside 16.6 ms. Open: the owner's look review and pan check.

### The dark patches over the Battle's back rows (2026-12-29, Windows)

**The report.** From the Battle's high view with GI on, the back rows of each army stood on dark patches that no caster explains (owner, with a screenshot). GI off has none.

**The cause.** Probes sit at whole cells, so a probe layer lies exactly on the Battle's ground at z = 0. A probe there has the empty voxel above the ground as its own, so G8's test (`RavenProbeInside`, its own voxel covered) passes it as valid. Yet every ray that leaves it downward crosses into the ground's voxel at once: about half its rays come back at distance 0 with the ground's dark inside instead of light. The 1 m cascade near the camera hid this where finer probes outweighed them; the patches lie where the 4 m and 16 m cascades light the far rows (the cascade view, `out/gi-lab-paused-cascades`).

**What was tried.** Each variant ran as a shader copy against the live Battle paused at load, high, the same view (`out/gi-lab-paused`). The number is how much darker the patch is than the rows beside it, in brightness of 255, on the left and right army:

| Variant | Left | Right |
| --- | --- | --- |
| GI as built | 21.1 | 15.6 |
| GI off | 13.9 | 7.4 |
| No visibility test | 21.2 | 14.2 |
| Ground-layer probes skipped | 9.7 | 3.2 |
| Only the lower layer of each cell | 19.3 | 13.3 |
| Only the upper layer | 7.9 | 5.6 |
| Inside test dropped (every ray at distance 0 marks the probe) | 12.3 | 5.6 |
| Probes moved half a cell | 11.4 | 6.3 |
| **A probe with more than a quarter of its rays at distance 0 switched off** | **8.7** | **3.7** |

The last is DDGI's rule for probes that see back faces, read through the voxel copy: it removed the patches on screen, and the remaining numbers are below GI off's because the rows themselves differ with GI. In Hall and Overlook it changed 0.26% and 0.04% of shaded pixels by more than 8 of 255. In the Battle benchmark, run back to back with the build before it, GI's row read 0.95 / 1.01 ms (typical / slow frames) in the high view against 1.08 / 1.23 ms before, and 1.21 / 1.31 against 1.34 / 1.53 in the close view (the GPU at 1,410–1,635 MHz and warm, 78–83 °C): no cost. GI-G's first step builds this rule into the engine, with relocation after it ([its record](#gi-g-steps-15--robust-probes-2026-12-29-windows)).

### GI-G steps 1–5 — robust probes (2026-12-29, Windows)

**Built** (`ProbeBlend.comp.hlsl`, `ProbeTrace.comp.hlsl`, `Raven/Probes.hlsli`, `Raven/SceneTrace.hlsli`, `VulkanProbes`):
- *Classification (step 1).* A ray touches when it meets a surface where it starts, or nearer than `TouchingDistance` (0.1) of the probe's clearance, or starts inside geometry (the tracer's Inside flag). More than `TouchingShare` (a quarter) of touching rays switch the probe off; once off it comes back below `ReturnShare` (an eighth), so a probe near the line does not flicker. It replaces G8's own-voxel test and `RavenProbeOffMoments`.
- *Relocation (step 2).* The clearance is the voxel size at the probe, at most `RavenProbeClearanceLimit` (a quarter) of its spacing. A probe nearer a surface than that moves away from the surfaces it sees, by no more than the room on the far side leaves; one farther than `MoveBackFrom` (1.5) clearances from everything moves back toward its grid point, keeping `MoveBackKeep` (1.25); never past `RavenProbeMoveLimit` (0.45 spacing). A placement image (one RGBA16F texel per probe tile) says where each probe's maps were traced from and whether it is off; a move buffer says where its next update traces. The CPU state word's New bit (bit 16) marks a slot holding a cell it has not traced, which traces from its grid point. A probe traced more than `RestartMove` (0.05 spacing) from where its maps were traced starts them afresh. Readers keep the grid point for the trilinear weights and use the traced position for direction and visibility, as DDGI does.
- *The bias (step 3)* is scaled by max(a quarter spacing, the voxel size at the point). *The blend zone (step 4)* is the existing one-cell fade; a switched-off probe's part goes to its cascade's other probes, and the coarser cascade fills in where all eight are off.
- *The tracer contract (step 5).* `Raven/SceneTrace.hlsli`: `RavenTraceScene` takes a `RavenSceneRay` and returns a `RavenSceneHit` (hit, inside, distance, normal, where its material lies); `RavenSceneBlocked` answers shadow rays; the material and surface size are read through it. The probes, the reflections and the light their hits get call only it; the voxel view keeps the raw walk.
- *F7's probe states view* (after LODs): grey on its grid point, blue moved, red off, dim magenta not yet held. F7's order now has one home for the scripts, `VIEWS` in `scripts/Test-Live3D.py`, which `Benchmark3D.py` reads.

**Delegated technical choices** (recorded for confirmation):
- *A probe inside geometry does not move out.* It is switched off and goes back to its grid point. The voxel copy holds surfaces, not solids, so it cannot tell which side of a covered voxel is open: the independent review showed that the nearest way out leads under a floor whenever the floor lies in the voxel above a probe layer. DDGI decides this with back faces, which a future triangle tracer behind the contract could give.
- *A ray at distance 0 touches whatever the clearance.* The first build missed the Battle's patches (21.2 / 17.1): the 4 m and 16 m probes under the back rows sit on the far face of the copy's coarsest level, which moves in 16 m steps. `RavenVoxelSizeAt` leaves that face out, so their clearance read 0, yet their rays walk into the level from there and meet the ground at once. A shader copy with this rule alone measured 8.4 / 3.5 before it was built in.
- Not caught, as before: a probe in the empty middle of a solid thicker than its clearance.

**Review.** An independent review with an adversarial check of each finding (three reviewers: shader logic, Vulkan and interfaces, contract and documents) confirmed nine findings and refuted none: the way out above; `Test-Live3D.py`'s F7 list, which would have failed the live check on the new view; two unnamed constants; and five comments or document lines that said more than the code. All are fixed.

**Checks** (Release, 2560 × 1440, high, the scenes paused or still; `out/gi-robust-2`):
- The Battle's high view: the patches are gone, 9.1 / 3.2 against 21.2 / 17.1 before (the lab rule's 8.7 / 3.7). The close and middle views look as before; their captures differ between runs too much for a pixel count, since the units' poses differ.
- Overlook: 0.04% of shaded pixels change by more than 8 of 255. Hall: 1.6% shaded and 7.7% in the indirect view, by eye the same picture.
- Flicker: in every scene, indirect-light frames two seconds apart differ on 0.4–1.7% of pixels by more than 8 of 255 (TAA's jitter and the turning rays). The build before was not measured this way.
- The test room's lights-off reading (G8) was not repeated: L switches the local lights, but the room's glowing panel stays lit.
- The Battle benchmark (`out/benchmark-battle-6zmssj2q`): GI's row reads 0.98 / 1.11 ms (typical / slow frames) in the high view and 1.23 / 1.34 ms in the close view, against 1.08 / 1.23 and 1.34 / 1.53 ms before the change, and 0.95 / 1.01 and 1.21 / 1.31 ms for the lab rule alone. Placement and moving cost up to 0.1 ms over the lab rule, and the total is still below the build before. The GPU clock under load was not recorded (345 MHz and 70 °C at idle right after). Both views hold 69 FPS at the 75 FPS cap; the frame and both whole frames are inside their budgets; the CPU's animation and transform rows stay over, as recorded for CR9.

### GI-G steps 6 and 7 — the screen-probe gather (2027-01-01, Windows)

**Built** (`ScreenProbes.comp.hlsl`, `ScreenProbeFilter.comp.hlsl`, `ScreenProbes.hlsli`, `SurfaceLight.hlsli`, `ProbeLight.comp.hlsl`, `VulkanProbes`, `VulkanFrameRenderer`):
- *The Screen probes pass* runs after ambient occlusion and before Probe light. It places one probe on the visible surface of each tile of `ScreenProbeTile` pixels (32 at high), with a 32-thread group for each. Each frame a hash picks the pixel the probe wants, and the group takes the nearest of 8 × 4 candidates spread over the tile that shows a surface. The probe's normal comes from the depth (`SurfaceAtPixel`).
- *Its 32 rays* are cosine-weighted, 8 turns by 4 rings, the same grid as the candidates, moved within their cell each frame. Each ray first marches 2 m across this frame's depth in 8 steps that grow with distance, interpolated in clip space. A hit there takes the last frame's light at the point it saw (`PreviousLight`). So units on screen shade the ground and each other (GI-G decision 5), though they stay out of the voxel copy. Otherwise the ray walks the voxel copy through the tracer contract, as the reflections do, but as a line, not a cone (see the checks before the joint review). A hit takes the surface's light (`SeenLight`, `UnseenLight`). A miss still inside the copy takes the probe grids' light there (`AheadLight`), and a miss past the copy takes the sky.
- *Each probe keeps* its rays as a first-order spherical-harmonic fit with the cosine folded in: four RGBA16F texels. They hold the light's constant part with the sky's share, then its changes along x, y and z, with the candidate cell and the octahedral normal in their alpha.
- *Probes near the camera share.* Where a tile spans less than `ScreenProbeSpacing` (0.25 m, the size of the copy's finest voxel), each block of 2 × 2 tiles traces one probe over the whole block and writes it into all four. At 16-pixel tiles this took the Battle's close view from 2.3 to 1.1 ms.
- *The Screen probe filter pass* blends each probe with its 3 × 3 neighbours. Each neighbour is weighed by a tent over the tiles, by how closely its normal matches (to the fourth power) and by its distance from the probe's plane. It costs 0.015 ms.
- *Probe light resolves them* (`GatheredLight`). Each texel blends the four nearest filtered probes, weighed by distance on screen, by normal and by plane. Where those leave less than a quarter of a probe, it falls back to the grids (`GridLight`, the light before this step). The result is blended with last frame's Probe light (15% new each frame), reprojected by the camera. It keeps that light only where last frame's texel was lit for a surface within 0.1 m of this one, plus 1% of the distance, measured in metres for either kind of camera (`RavenViewDepth`, shared with the outline pass). The history is skipped on the first frame, after a camera cut, and after a view that does not light from probes. The Probe light image and the scene's reading of it are unchanged, so the scene pass and every material are unchanged.
- *The previous frame is reused in every anti-aliasing mode.* The previous camera used to exist only with TAA. Now it is kept under SMAA and without anti-aliasing too, so the gather's history and screen rays, and the reflections' reuse, work in all three (`NextTemporalView`). The traced passes take the previous scene image as light only where that frame showed the scene's light: the shaded view, the probe views over it, or the view without GI (`ShowsLight`). Debug views such as normals or roughness hold other values there.
- *Tiers (step 7).* High runs the gather at 32-pixel tiles. Medium keeps the grids alone, because the gather takes medium's diffuse light over its 1.0 ms (GI-D) in every scene measured (table below). Low stays off. `--screen-probes 8|16|24|32|off` and `RendererConfig::ScreenProbeTile` override the tier. The tile must be a multiple of 8, so the candidates cover it evenly; another config value keeps the tier's, with a warning. `--gi off` turns the gather off with the rest of GI. The F7 *indirect light* view shows its result without its screen rays, since that view's scene image holds no shaded scene for them to read.

**Delegated technical choices** (recorded for confirmation):
- *32-pixel tiles at high, not the 16 that GI-G decision 1 named.* At 16 the Battle's GI row (probes and reflections, 2.0 ms) reads up to 2.87 ms on slow frames in the close view; at 32 with the filter it read 1.75 in the first build and 1.91–1.98 in the final code (checks before the joint review). The owner kept it as built (decision 3, 2027-01-01): the budget is not the current focus, and the tile can change on better hardware through `--screen-probes` or `RendererConfig::ScreenProbeTile`.
- *32 rays, not 64.* At 16-pixel tiles in the Battle's high view, 64 rays cost 1.06 ms and 32 cost 0.74, on the same build; the filter and the history average them.
- *The screen march is short* (2 m): it is for contacts, the gaps between units and the foot of a wall, where the voxel copy (0.25 m near the camera, without units) is too coarse. Light from farther comes from the voxel walk. Both parts in one shader cost more than apart (register pressure), so the march is kept to 8 steps.
- *The voxel walk's misses take the grids' light, not the sky,* while the ray is still inside the copy: the copy ends at a distance, and a ray that leaves it unseen would otherwise light a valley as open sky.
- *The rays' hits are limited* (`LimitLight`, the reflections' rule), so one bright texel cannot light a probe alone.
- *Sharing is decided per block,* from the depth at the block's centre, so the four tiles always agree.
- *A screen ray that meets a surface from behind stops there* and takes the light of the side the camera sees, such as a unit's far side. The voxel copy holds no units, so letting the ray go on would light the ground through them.
- *A probe whose walk starts in a covered voxel takes the grids' light for its surface,* and a reflection there the grids' light for its surface less the sky's share. Beside a wall's foot the start one and a half voxels up lies in the wall's voxel, and the copy cannot tell which side is open (checks before the joint review).

**The look.** The first build passed its pixel counts but not the owner's eye. Close up, the Battle's close view showed blotches a probe wide on armour and ground, grey fringes trailing the silhouettes, and faint copies where units had stood (owner, 2027-01-01: "you don't see any problem in this image?"). The independent review below had found two of the causes. The history tested the depth at one pixel but took its light from another, and it accepted a surface 5% of the distance away, half a metre at 10 m, so a unit walking past the ground kept the ground's light. The probes also had nothing between them and their 32 rays. The filter and the metre-based history test fix these. `out/gather-look/close-fixed.png` shows the same region with no gather, the first build and the fixed one: the blotches and copies are gone, and the gaps between units are evenly darker. Soft edges remain on units in the background, where the light is read at half resolution.
- Hall and Overlook look the same by eye with and without it: a mean change of 0.93 and 0.51 of 255. 1.5% of Hall's pixels are more than 8 darker, at the feet of its pillars.
- Flicker: in the still scenes, frames 40 apart differ no more with the gather than without it (Hall 0.07% of pixels by more than 8 of 255, Overlook 0%).

**Measurements** (Release, 2560 × 1440, high, TAA; the GPU at 1,635 MHz under load, 55–75 °C; the final code's are in the checks before the joint review). Typical / slow frames, ms:

| Setting | Battle high: GI row | Battle close: GI row | Battle close: Screen probes | GPU whole frame, close |
| --- | --- | --- | --- | --- |
| Before (grids alone) | 0.98 / 1.11 | 1.23 / 1.34 | — | — |
| 16-pixel tiles, not shared | 1.66 / 1.77 | 3.65 / 4.15 | 2.33 | — |
| 16-pixel tiles, shared | 1.67 / 2.04 | 2.44 / 2.87 | 1.13 / 1.31 | 8.38 / 9.66 |
| **32-pixel tiles, shared, filtered (high)** | 1.25 / 1.30 | 1.61 / 1.75 | 0.37 / 0.43 | 7.11 / 7.58 |

The Battle's GI row budget is 2.0 ms for probes and reflections together; the reflections alone take 0.82–0.88 ms in the close view. Both views hold 69 FPS at the 75 FPS cap, and the frame and both whole frames are inside their budgets (`out/benchmark-battle-3r5qjnko`; 16 in `out/benchmark-battle-t789zteu`).

| Scene (high, before the filter's 0.015 ms) | FPS, GPU typical / slow: with the gather | Without | GI's diffuse passes (Probes, Screen probes, Probe light): with | Without |
| --- | --- | --- | --- | --- |
| Hall | 113.1, 7.22 / 8.11 | 123.2, 6.65 / 7.45 | 1.23 / 2.10 | 0.66 / 1.03 |
| Overlook | 125.0, 5.69 / 6.47 | 129.4, 5.19 / 6.00 | 0.95 / 1.62 | 0.47 / 0.84 |
| 50k field, 256 lights (two runs each) | 95.4–97.5, 10.10–10.15 / 10.96–10.98 | 97.5–98.6, 9.59–9.81 / 10.59–10.61 | — | — |

- Hall's slow frames read 0.1 ms over GI-D's 2.0. They are the every-third-frame pattern recorded in G7, where work outside the engine lands on the GPU: the Probes pass alone reads 0.50 typical and 0.91 on slow frames, with or without the gather (`out/gather-showcase-fu7mijk1`).
- The 50k field's CPU preparation is unchanged: 2.13–2.16 / 2.47–2.71 ms with the gather, against 2.17–2.23 / 2.68–3.06 without (`out/gather-field-xuqexom1`).
- At medium (`out/gather-medium-ferop79e`), the gather at 32-pixel tiles would take GI's diffuse passes to 1.17 / 2.06 ms in Hall, 0.79 / 1.25 in Overlook and 0.91 / 1.51 in the Battle's close view. Without it they read 0.56 / 0.89, 0.37 / 0.42 and 0.40 / 0.74. That is over medium's 1.0 ms everywhere, so medium keeps the grids alone.

**Review.** An independent review with an adversarial check of each finding (three reviewers: shader logic, Vulkan and host, rules and documents) confirmed 14 findings (18 reports, some found twice) and refuted 3. All 14 are fixed:
- Without TAA, the gather had neither history nor screen rays.
- Debug views leaked their colours into the gather's history.
- The history's depth and light came from different pixels.
- `Benchmark3D.py battle --screen-probes off` failed its pass check.
- Tiles that were not a multiple of 8 left pixels that could never hold a probe.
- `AddScenePasses` and `ParseGraphicsOption` had grown past 80 lines.
- Repeated helpers (the sky's diffuse light, the previous frame's reprojection, the hash, the sky's blur) and the probe texel count are now in one place each.
- The surface passes' differences, before spread over ternaries, now live in one table (`SurfacePassShapes`).
- Comments that no longer matched the code are rewritten.

A second review of the fixes (two reviewers, each finding checked adversarially) confirmed 7 more findings, all fixed:
- The history's distance test had left out a term of the depth. That made it up to five times stricter on far ground than intended, so distant ground lost its smoothing. An orthographic camera's test was a share of the depth instead: loose near the camera, where units walking past the ground would have left copies. Both now compare metres.
- The filter's header said it kept each probe's sky share; it blends it.
- The screen probes' ray count and candidate grid now live in `Raven/Limits.hlsli`. A compile-time check keeps every allowed tile a whole number of candidate grids.
- An unknown surface pass throws instead of recording nothing.
- `RendererConfig`, `DevelopmentReload.md` and `VisualQualityDesign.md` said anti-aliasing `none` draws each frame alone. GI's light now reuses the previous frame in every mode, so identical frames need `--gi off` too, as the live check passes.

**An older defect found on the way.** The live check failed after a window resize, on the last commit as well as with this work. The shadow cascades' span, steadied on 2026-12-30 (`ShadowFitHold`), narrows only by two steps at once. A logged run showed the span at 2–16 m before the resize, 2–19 m at the larger size, and 2–19 m again back at the first size, from the same measured depth. So every shadow edge had moved by part of a texel. A window resize rebuilds the frame renderer, and neither a rebuild nor a resize restarted the span. Now both do, as a cut does. A cut and a resize also drop the depth ranges measured before them (`ForgetDrawnDepth`), so a level load no longer fits the new level's cascades to the old level's depth.

**Checks.** Release builds without warnings. All 24 Debug tests pass, the determinism check included. The live check passes: reloads, every F7 view, and Hall with TAA and SMAA under synchronization validation (`out/live3d-x64-debug-de32c76`). The history fix of the second review came after the measurements; it changes a few instructions in Probe light, which took 0.12–0.14 ms before it (the final code's are in the checks before the joint review).

**Checks before the joint review (2027-01-01).** The checks the final code had not had, run before GI's joint review:
- *The closed test room lit from outside, fixed.* With its lamp off (L) and the green panel at `emissive-luminance 0`, the room read 216.7 of 255 in the indirect light view and 218.6 shaded: nearly white. The last commit reads 0.03. Two causes, found by swapping one shader line at a time in the running engine:
  - *The gather's cone.* Each ray widened by 0.4 m per metre, about its share of the hemisphere, so from a metre or two out it walked the 1 and 2 m voxels, whose faces lie well outside a 0.25 m wall, and met the daylit outside. As a line the room read 18.6. A cone of 0.1 read about 150; 0.05 read 19.
  - *Walks that start inside the wall.* Beside a wall's foot the walk's start, one and a half voxels out from the floor, lies in the wall's voxel. The tracer marks such a hit Inside, and its light was the wall's outside. All of a probe's rays start at the same place, so such a probe now takes the light the grids give its surface, as the light pass does where no probe covers a texel (`GridLight`); the reflections do the same. Three other rules were tried. Taking the rays as dark also read 0.00, but an independent review showed it would darken wall and rock bases outdoors, where the start is in open air beside the wall. The grids read at the start, inside the wall, read 22.9, and the grids read along each ray 96.
  - Now the room reads 0.00 shaded with the gather and without it (the last commit: 0.00). In Hall and Overlook the rules differ only as much as two runs of one build do (0.1–0.4 of 255 on average).
- *The indirect light view in the closed room* reads 11.5, in thin lines along the wall bases, the ceiling's edges and one corner; the last commit reads 0.03. In that view the reflections, like the gather, have no shaded image to read (`ShowsLight`), so their hits and contacts on screen take the grids' light, which a thin wall lets through at its edges. The shaded view reads 0.00. It is a limit of the debug view, not of the image players see.
- *The fixes' cost.* A line walks more voxels than a cone, so everything was measured again on the final code (with the dark rule for inside starts, which the grids rule replaced afterwards; the Battle was timed again with it, below):

| Scene (Release, 2560 × 1440, high, TAA) | FPS, GPU typical / slow: with the gather | Without | GI's diffuse passes: with | Without | GPU clock |
| --- | --- | --- | --- | --- | --- |
| Hall (two runs) | 110.6–118.4, 6.98–7.24 / 7.87–8.16 | 121.3, 6.69–6.72 / 7.54–7.64 | 1.13–1.17 / 1.94–2.01 | 0.66 / 1.03 | 1,440 MHz (1,290–1,590) |
| Overlook (two runs) | 130.7–133.8, 5.66–5.91 / 6.32–6.46 | 132.4–137.0, 5.17–5.41 / 5.86–6.01 | 0.90–0.95 / 1.47–1.62 | 0.46–0.48 / 0.82–0.84 | same |
| 50k field, 256 lights (two runs) | 95.8–96.1, 9.96–10.11 / 10.83–10.91 | 97.6–97.7, 9.76–9.83 / 10.45–10.72 | 1.34–1.35 / 1.73–1.83 | 0.96–0.97 / 1.33–1.42 | 1,275 MHz (1,200–1,590) |

| Battle (Release, 2560 × 1440, high, TAA, 75 FPS cap) | FPS | GI row, high | GI row, close | Screen probes, close | GPU whole frame, close | GPU clock |
| --- | --- | --- | --- | --- | --- | --- |
| With the gather (two runs) | 69.2–69.4 | 1.24–1.25 / 1.33–1.34 | 1.75–1.78 / 1.91–1.98 | 0.45 / 0.51–0.52 | 7.64–7.82 / 8.32–8.64 | 1,545–1,575 MHz |
| Without | 69.3–69.5 | 0.98 / 1.05 | 1.28 / 1.39 | — | 7.25 / 7.82 | 1,545 MHz |
| The final rule for inside starts (one run) | 69.2–69.5 | 1.24 / 1.30 | 1.70 / 1.86 | 0.43 / 0.49 | 7.46 / 8.01 | 1,605 MHz |
| 10,000 units (`--wide`, recorded only) | 69.3–69.5 | 1.12 / 1.23 | 1.78 / 1.97 | 0.44 / 0.50 | 8.47 / 9.36 | 1,485 MHz |

  The line walk costs the close view's GI row about 0.1 ms over the cone (1.66–1.72 / 1.79–1.89 with it, measured earlier the same day), which leaves it inside the 2.0 ms on slow frames, barely. Both views stay at 69 FPS under the cap, and the frame (14.47 / 15.10–15.14) and both whole frames are inside their budgets. The CPU rows that go over are the ones the Crowds review accepted (two allowed; three with 10,000 units, whose CPU the Crowds record already names). The 50k field's CPU preparation is unchanged: 2.10–2.25 / 2.43–3.22 ms with the gather, 2.04–2.24 / 2.44–2.66 without. Hall's slow frames still touch GI-D's 2.0 (2.01 once), the pattern noted above. Evidence: `out/gi-final`, `out/gi-final2` and the `out/benchmark-battle-*` folders they name.
- *The look after the fixes.* Hall and Overlook, settled, with the fixes and without them swapped in the same run: Hall differs by 0.52 of 255 on average and 0.18% of its pixels by more than 8, speckled over the floor and ceiling where the two builds' ray noise differs; Overlook by 0.15, none by more than 8. By eye they are the same (`out/gi-look`).
- *How fast GI follows an edit, with the gather (measurement 4 again).* The sun turned: first shown 2 frames after the edit, within 10% after 16 more. The test room's panel off: 2–4 frames, within 10% after 8–12. Hall's torches off cannot be timed in the indirect light view with the gather: that view has no shaded image, so the gather there lacks the torches' light on the surfaces its rays meet, and the edit changes the view by 0.25 of 255, too little against its settling. Timed in the shaded view instead, the image comes within 10% of its settled look 14 frames after the torches go off with the gather and 18 without. Every edit's change is smaller than in December (Hall's torches 1.6–1.7 of 255 without the gather, the panel 7.9–9.5, against 4.0 and 84.7); the last commit reads the same, so that came with the steps before this one, not with the gather.
- *The Battle's close view by eye,* with the final code, with and without the gather (`out/gi-look-close/pair.png`, `crop.png`): the gaps between units are a little darker with it, with no blotches, copies or dark bands. The review sheet for the owner, `out/gi-look-show/review-sheet.png`, sets the Battle's close view, Hall and Overlook side by side, without the gather (as medium and low draw them) and with it (high), all from the final code.
- *Synchronization validation:* the Battle's close view with TAA through every F7 view, and with SMAA, runs clean.
- *The live check* now also runs the gather under synchronization validation: every F7 view, Shift+F7 through low, medium and high, a resize, and a reload of `SurfaceLight.hlsli` that both the gather and the reflections include. It passes (`out/live3d-x64-debug-40feb88`), and so do all 24 Debug tests.
- *The CI-equivalent build* (a fresh clone of the working tree, the vendored check, Debug and Release with warnings as errors, 23 CPU tests each) passed before the two fixes and again after them.
- *Not checked:* light through a thin wall that two rooms share, with emission on one side only; the Mac, which has not run GI since 2026-12-21.

### GI's joint review (2027-01-01)

Held one decision at a time on the agenda the checks before it left (four decisions).

1. **The look: accepted** (owner, 2027-01-01: "Accept the look, let's move to next step. However, if I find problem later, this can be reopened"). It covers the review sheet (`out/gi-look-show/review-sheet.png`: the Battle's close view, Hall and Overlook, with and without the gather) and stays open to reopening if the owner finds a problem later. The hand check of an RTS-height pan for crawl (G8 checklist item 3) is still the owner's to do at the laptop.
2. **Medium and low without the gather: kept as built** (owner, 2027-01-02: "Keep as built for now"). With the gather, medium's diffuse light goes over its 1.0 ms (GI-D) in every scene measured, 0.8–1.2 ms typical and 1.3–2.1 on slow frames; as built it reads 0.4–0.6 and 0.4–0.9. "For now" leaves it open: a cheaper gather for medium, such as one at a quarter of the screen's size, was neither built nor measured, and `--screen-probes` or `RendererConfig::ScreenProbeTile` already turn it on at medium; low keeps no probes for it to use.
3. **The known limits: accepted for now** (owner, 2027-01-02: "Accept them for now"). Each can come back as its own piece of work. Seen by players: normal maps do not reach the bounce light or the reflections (T6, G5); units in the background have soft edges in their bounce light, read at half resolution (the look, step 6); reflections stay grainy on some surfaces, which needs a denoiser, a scope question, and the brightness limit dims mirror-like reflections of lamps (2026-12-25); far ground under dense small objects reads darker, most likely from the coarse far voxels (G5, G5b); and a glowing surface on a thin wall two rooms share may light the room behind it, since a voxel keeps one emitted light for both its sides (never tested). Seen by designers: the F7 *indirect light* view misses local lights' bounce at high, and at medium and high shows a little light in the closed test room that the shaded view does not (checks before the joint review); code the driver has never compiled reaches the screen in up to 3.3 s (measured on the M1 Pro); and a warm lit fragment edit shows in 434–450 ms against its 300 ms target (2026-12-25, cause not found). The [Lighting guide](LightingGuide.md) lists the ones that matter when lighting a scene, and [DevelopmentReload.md](DevelopmentReload.md) the two shader times.
4. **Commit and push: approved** (owner, 2027-01-02: "Commit and push"). One commit on `master` holds steps 6 and 7, the shadow span's restart on a resize, a rebuild or a cut, the outline's shared depth helper, the host's `--screen-probes` option, the benchmark's and live check's gather steps, and these records. Before it: the Debug tests (24), the live check with the gather under synchronization validation, and the CI-equivalent build, Debug and Release with warnings as errors, all passed on the final tree. Still open after the review: the owner's hand check of an RTS-height pan (item 1), and the Mac, which has not run GI since 2026-12-21.
