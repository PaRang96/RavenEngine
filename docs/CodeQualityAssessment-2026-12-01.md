# RavenEngine Code Quality Assessment (2026-12-01)

Status: proposal for owner review. Reviewed revision: `cfca9dd` on `master`. Nothing was built or run for this assessment; every number is either a recorded measurement (cited), read from existing build logs (cited), or labeled "estimate" or "derived".

## 1. Purpose and method

**What we looked for.** The owner asked us to "find slops and slowing down sections, or readability" in the code. We used three lenses:

- **Slop:** dead or padded code. Comments that restate code or describe finished history; comments that contradict the code; functions, members, parameters, includes or files with no caller; copies of one fact or helper that should be one (CodingRules rule 1); checks that cannot trigger; unnamed tuning numbers (rule 6); wrappers that add nothing; leftover scaffolding from M6B, M7 and M8 steps.
- **Slow:** cost where it matters. Each claim states its frequency: per frame, per pass, per pixel, per entity per frame, per fixed step, per reload, per load, per build.
- **Readability:** functions too long or too nested to review safely (rule 7), unclear names, hidden ordering or lifetime rules, files that do several jobs, missing "why" comments on non-obvious code, style drift from `AGENTS.md`.

**Terms.**

- *Typical frame (p50):* the median frame; half the frames are faster.
- *Slow frames (p95):* the frame time that 95% of frames beat; it describes the slowest one-in-twenty frames.
- *CPU preparation:* frame work minus the fence, acquire and present waits (`docs/Benchmark3D.md:85`, `scripts/Benchmark-Windows3D.py:165-166`). It includes game `Update`.
- *Snippet:* one small, reviewable change of one to three files that the owner applies.
- *Contract batch:* the single per-phase batch of edits to contract-hashed inputs (public headers, `RavenBuildSettings.cmake`, `RavenGame.cmake`), so games rebuild once per phase (rule 10).

**How.** Nine panelists each reviewed one area at `cfca9dd`, read-only:

| Area | Scope |
|---|---|
| RFRAME | Render world, render graph, GPU scene, frame renderer, readback, cull/scatter/depth-range shaders |
| RLOOK | M8 shading, lighting and post (environment, exposure, lights, cascades, TAA, SMAA, tone map, `Material.hlsli` and friends, Samples shaders) |
| RRES | Vulkan resources, pipelines, shader interfaces and library, materials, device bootstrap, renderer public headers |
| CORE | Application, GameSession, GameModule, ReloadService, JobSystem, logging, crash diagnostics, host |
| DATA | ECS, Scene, SceneFile, SceneProject/SceneSession, tools, component headers |
| ASSET | AssetStore, ContentIndex, model importers, images, text, UI |
| GP | Physics, input, audio |
| BLD | Platform layer, CMake, scripts, packaging, CI |
| GAME | Games/Samples, Games/Arena (as the determinism and measurement harness only), Tests, benchmarks |

Round 1: each panelist wrote findings with file:line evidence. The lead spot-checked the high-impact claims in code (section 12 lists what was confirmed). Round 2: each panelist answered cross-area questions, challenged other findings and re-rated their own. This document is the lead's ruling on that discussion: duplicates merged, refuted claims dropped, severities settled with reasons. A verification round (below) then corrected it.

**Relation to earlier work.**

- `docs/CodeQualityAssessment-2026-11-26.md` (IDs `CQ-*`, at `1633f31`) is the baseline. Section 4 gives the status of every one of its findings.
- `docs/CodingRules.md` (11 rules, adopted 2026-11-27) grew out of it. Seventy-one commits landed after `1633f31`, and most of the new code (M6B, the FD-27 follow-up, M7, M8 V0-V6 and V9) was written after the rules were adopted. Section 5 checks how that code follows them.
- `docs/ArchitectureAssessment-2026-11-26.md` (`AA2-*`) is history. Architecture findings are not re-reported; AA2 IDs appear only as overlaps.

New finding IDs have the form `CQ2-<AREA>-NN` with areas RFRAME, RLOOK, RRES, CORE, DATA, ASSET, GP, BLD, GAME and X (cross-cutting).

**Verification round.** After the panel, an adversarial verification round re-read the cited code at `cfca9dd` (read-only, nothing built or run):

- Each of the 10 high findings was checked alone by its own verifier. The 54 medium findings were checked in batches by area. Low findings were not verified one by one; they were covered only by the citation spot-checks below.
- Two citation checkers re-opened file:line references across the document and reported 26 wrong or past-end citations; all are corrected in place.
- A follow-up-table checker re-checked 78 rows of section 4 and found 6 problems (two false statuses, one withdrawn finding counted as fixed, one partly-fixed row, one miscount, one wrong total); all are corrected.
- A completeness critic listed files the panel never cited and proposed six new findings; a separate verifier confirmed all six (two with corrections). They are added as `CQ2-ASSET-15`, `CQ2-DATA-10`, `CQ2-GAME-11`, `CQ2-RRES-13`, `CQ2-CORE-14` and `CQ2-GP-10` with Sources "completeness critic"; the critic's coverage gaps are listed in section 12.
- No finding was refuted. Three were rated "overstated" (`CQ2-RLOOK-03`, `CQ2-CORE-04`, `CQ2-ASSET-13`) and kept at low severity. Each verified finding carries a **Verification** line with the verdict and any severity change; section 12 has the full table.
- Result: 124 findings (118 from the panel plus 6 from the critic): 7 high, 46 medium, 71 low. Verification lowered four high findings to medium (CQ2-RFRAME-02, CQ2-ASSET-03, CQ2-BLD-02, CQ2-GAME-01), kept CQ2-BLD-03 high only on a measurement condition, and lowered 14 medium findings to low (CQ2-RFRAME-07, -08, CQ2-RLOOK-03, -05, -06, -11, CQ2-CORE-04, -05, CQ2-DATA-04, CQ2-ASSET-13, CQ2-BLD-05, -07, CQ2-GAME-03, -05); the critic added one high (CQ2-ASSET-15).

Several findings name a measurement as their first step; those measurements decide whether the later steps are built.

**Severity scale.** High: measurable cost on a goal-scale hot path (per frame at 1440p or 50k, per entity at 100k, the edit-reload loop), or slop or readability that has caused or is likely to cause a bug. Medium: real but contained. Low: polish. No finding is critical: nothing found blocks a v1 or M8 goal.

## 2. Executive summary

**Verdict.** The engine is in fair shape and the trend is mixed.

- Structure improved. The declarative render graph, the shared full-screen and readback classes, the asset-kind table, the field matcher, the GameModule watch state and the platform capability table are good designs that the next steps can build on. The FD-27 follow-up cut the render-world sync by four times, and every M8 step recorded per-pass GPU times at 1440p.
- Discipline did not hold. The coding rules were adopted on 2026-11-27, yet code written after that date repeats the exact patterns the rules name. The barrier helper went from two copies to four, and frames in flight are now declared in five classes (four of them after the rules). A 12-slot pass array already drops the 13th pass of the SMAA graph. File limits disagree at five to seven sites, and four hand-copied readers of the `raven-*` text formats drifted. Functions are past the ~80-line limit, many of them grown or written after the rules without the split rule 7 requires. Items scheduled "before M6B", "before B4" or "with B5" were skipped and are not tracked in `TODO.md`.
- Five defects were found by reading:
  - debug and collider lines are pushed behind their meshes since reverse-Z (`CQ2-RLOOK-01`);
  - a legal scene edit, or an overflowing nested scale, can end the process through the local-light gather (`CQ2-CORE-01`);
  - model sidecars cut part names at the first `#`, so FD-23 repeat names (`Name#2`) are written but cannot be read back, and the model drops out of the index (`CQ2-ASSET-15`; latent for FBX, reachable today by a glTF node whose own name contains `#`);
  - the F10 collider view goes blank after every scene restart (`CQ2-GP-09`);
  - the frame trace drops the SMAA Output pass time (`CQ2-RFRAME-02`; started with the depth prepass in `cfca9dd`, no recorded measurement lost yet).
- One synchronization gap in the render graph (`CQ2-RFRAME-01`) is a data race by the Vulkan rules every frame; no corruption has been observed. The live check's synchronization validation has not run the TAA or SMAA graphs since V5's Exposure pass (`CQ2-BLD-13`).
- The iteration loop carries recorded overheads nobody chose. C++20 module dependency scanning (`CQ2-BLD-01`, about 0.6-0.72 s, switched on silently by the CMake 3.28 floor in `2ac719b`) and always-run content staging (`CQ2-BLD-02`, 0.24-0.28 s Debug) together cost about 0.85-1.0 s of every host edit build (read from `.ninja_log`).

**Scorecard.** Ratings: good / fair / poor. The trend word compares with 2026-11-26.

| Area | Slop | Speed | Readability |
|---|---|---|---|
| RFRAME | fair, worse: B5 deletion clean, but barrier helper x4, FrameSlots x5, a 12-pass limit already outgrown, dead visibility helpers | fair, better: sync 2.31-2.41 to 0.53-0.54 ms (p50) at 50k all moving; static frames still repeat per-view work; 6.4 MB per-frame upload copied twice | fair, same: render graph and readback class are clear; eight functions run 100-135 lines; one misleading barrier rule |
| RLOOK | fair, worse: BRDF and sky math written twice, C++/HLSL limits untied, enums re-encoded as integers, one stale reverse-Z line is now a defect | good, same: every step measured at 1440p and far inside the floor (50k field 8.5-8.7 ms GPU); depth prepass 2.3-2.5 ms is the one unexamined pass | fair, same: units and why-comments are the best in the engine; `Material.hlsli` mixes contract and engine; three functions 99-160 lines |
| RRES | fair, mixed: one SPIR-V parser and one upload path (fixed); pipeline create-info copy #4, bindless literal x7, program table unguarded, device features in three hand-synced lists | fair, better: per-frame negligible, per-load much better (VMA, upload batch); full-screen reload re-bakes environment for nothing (development, under 2 ms GPU) | fair, worse: 194- and 169-line constructors grown without split; 29-program registry in at least eight hand-kept sites |
| CORE | fair, same: GameModule cleaned up; kelvin range x4, lease lookup x6, rotation code x3, stale diagnostics comments | fair, same: FD-27 met; JobSystem notify-after-return still open (formally UB, benign on MSVC); reload service keeps 103 copies of one file; per-step buffers thrown away | fair, worse: `GameModule::Watch` 153 to 74 lines; `Application::Run` 444 to 495, `GameSession::Render` 99 to 191 |
| DATA | fair, mixed: one field matcher with registration-time rejection; tool limits, project writers and four `raven-*` line readers duplicated and drifting | fair, better per frame: world pass 0.93-1.02 ms (p95) at 50k all moving; load path unchanged (600 ms instantiate at 200k) | fair, worse: `SceneProject::Decode` (169 lines) edited after the rules without a split |
| ASSET | fair, mixed: AssetKinds table landed; glTF name paths break the written contract; the sidecar reader drops `#` part names; importer limits drifted | fair, worse per load: per-part whole-file reparse, serial preload, rescan per save (all unmeasured on M8 content) | fair, worse: `ContentIndex.cpp` six jobs; `ScanContent`'s 76-line branch hides a repair bug; `UiContext::Draw` unsplit |
| GP | fair, better: BodyState and Decompose fixed; old dead stats and duplicates untouched; one misleading comment over correct code; a saved-bindings key that context names can break | good, same: all measured paths inside budget (1.0/1.6 ms at 1,000 bodies) | fair, same: strong why-comments; `StepWorld` 188 lines |
| BLD | fair, mixed: excellent seams (capabilities, manifests, leak check); a tracked smoke that cannot compile; version readers in eight pairs | poor, worse: module scan, staging and PDB hashing in front of every build and reload | fair, same: many excellent why-comments; 270-line `live()`, 141-line `WindowProc` |
| GAME | fair, mixed: Arena duplicates fixed; tool IDs in five places plus a script (all still matching); the reference game polls raw keys for movement | fair, worse: 0.5 ms rotor loop (likely from an out-of-app probe) on the benchmark-only 50k all-moving path | fair, mixed: Arena reads as a model; `SamplesTool.cpp` 284 to 844 lines |

**Top fixes, in priority order.**

1. `CQ2-RLOOK-01` + `CQ2-GP-09` + `CQ2-GP-05`: restore the physics iteration view. Fix the reverse-Z debug-line nudge (one shader line), re-apply the collider view after `PhysicsWorld::Clear`, and stop building the Jolt world twice per scene start.
2. `CQ2-CORE-01`: make the local-light gather reject degenerate or non-finite axes and positions instead of calling a throwing `Normalize` (one file). Today a rotated light under a zero-scale group ends the host.
3. `CQ2-BLD-13` then `CQ2-RFRAME-01` + `CQ2-RRES-01`: first prove the live check's synchronization validation catches a removed barrier and extend it to TAA, SMAA and auto exposure. Then fix the render graph's read-after-read merge (one file) and the texture transition stage. The merge fix rests on the Vulkan rules, not on validation output, so it lands before V7 even if proving the layer takes longer.
4. `CQ2-BLD-01`: turn off C++20 module scanning (one line). It removes about 0.6-0.72 s of recorded serial work from every host edit build; its share of the game-edit reload is an unconfirmed estimate until re-measured.
5. `CQ2-ASSET-15` then `CQ2-ASSET-03`: make the sidecar reader quote-aware so `#` in part names round-trips, then give glTF and FBX one persisted name-path rule (FD-23's plain `(unnamed)` and `#n`), with `DeriveAssetId` marked "file format; never change", before more glTF content is imported.
6. `CQ2-BLD-03`: measure the reload trace, then hash game outputs only when size or time changed (derived 98-180 ms of output hashing per Debug rebuild).
7. `CQ2-RRES-02` + `CQ2-RFRAME-08` + `CQ2-RRES-04` + `CQ2-RFRAME-02`: one Vulkan helper file, one `FramesInFlight`, a guarded shader program table, and a pass-capacity check, before V7 adds its passes and programs.
8. `CQ2-BLD-02`: take content staging off RavenCore's order-only path and make it per-file (241-283 ms Debug, 576-612 ms Release recorded per host build).
9. `CQ2-GAME-01`: move the 50k benchmark rotor loop out of the puzzle code and skip the bit-identical wraps (0.5 ms, most likely an out-of-app probe figure; re-measure in the app).
10. `CQ2-BLD-04`: delete the broken Raven3DSmoke, keep its build-only DLL check runnable without a GPU, and move its other unique checks into the live check; fix the two doc lines that give current instructions.
11. `CQ2-CORE-03` (with `CQ2-CORE-04` step 1): make fatal C++ errors in player builds produce the C3 crash report, with recent problems in its log copy.
12. `CQ2-X-04`: put every skipped scheduled item that rides with a currently scheduled step into `TODO.md` with a "rides with" column, so they stop disappearing.

## 3. Patterns worth copying

These are the designs new code should imitate. File:line references are at `cfca9dd`.

**Renderer**

- **Declarative render graph.** Passes declare attachments and reads; the graph creates per-slot images, places barriers, stores depth only when a later pass uses it, and times each pass (`VulkanRenderGraph.cpp:78-123, 168-184, 255-372`). `BuildGraph` reads like the frame diagram (`VulkanFrameRenderer.cpp:416-525`). `CQ2-RFRAME-01` fixes one rule inside it; the design stands.
- **Reusable GPU reduction with readback.** `VulkanReadbackCompute` reduces an image and reads the words after the slot's wait; `VulkanDepthRange` is 37 lines on top of it and exposure reuses it (`VulkanReadbackCompute.cpp:193-227`, `VulkanDepthRange.cpp:1-37`, `VulkanExposure.cpp:11-15`).
- **One create-info for many pipelines.** `VulkanFullscreenPipeline.cpp:11-119` serves ten full-screen pipelines. Copy this shape, not the four per-class create-info blocks (`CQ2-RRES-03`).
- **Layouts derived from C++.** `GetBufferLayouts` and push-constant lists use `offsetof`, so a reloaded shader whose layout drifted is rejected and the last good one kept (`VulkanGpuScene.cpp:220-269`, `LitShaderInterfaces.cpp:11-24, 64-72`); `static_assert`s pin every record (`RenderWorldState.hpp:42-44, 71-74`).
- **Transactional upload batch.** The keep list grows before anything is recorded, staging is retired on the timeline, and upload GPU time is read only after completion (`VulkanUploadBatch.cpp:95-168`, `VulkanMesh.cpp:195-200`).
- **Narrow vendored seams.** One translation unit includes `vk_mem_alloc.h` and no header names VMA types (`VulkanMemory.hpp:9-12`); SMAA's porting macros map onto bindless loads without touching `ThirdParty/smaa` (`Smaa.hlsli:35-50`, `VulkanSmaaTextures.cpp:3-5, 26, 32`).
- **Units and why in shader math.** `Frame.hlsli:12-54` gives the unit of every field; `Material.hlsli:302-326` documents the shadow filter's gather order; `DepthRange.comp.hlsl:1-6` explains reverse-Z bit ordering; `Temporal.frag.hlsl` and `ToneMap.frag.hlsl` cite their sources.
- **Parallel placement with ordered follow-ups.** FD-27's workers write only their own slots and hand structural work back, applied in run order; verified bit-identical to one thread (`RenderWorld.cpp:212-299`, `Scene.cpp:548-621`).

**Core and data**

- **State machine with named transitions.** `GameModule.cpp:296-333` keeps the build worker's state in one `WatchState` with the transitions listed above it; `Watch` went from 153 to 74 lines.
- **Tiered error boundary.** `StageBoundary` states FD-06's tiers in one place and logs a repeating failure once (`Application.cpp:76-148`).
- **Bounded logger.** An 8,192-line queue that counts drops instead of stalling, one writer thread, named limits (`Log.cpp:28-34, 117-149`).
- **Crash handler on its own thread and stack.** The crashed thread only wakes a writer started at install with its own stack (`Win32Diagnostics.cpp:231-248, 276-303`). `CQ2-BLD-07` corrects one comment about it.
- **Registration-time rejection.** One field matcher rejects alias chains, swaps and double claims when registered (`FieldMatching.hpp:12-39`, `Registry.cpp:489-500, 579-595`). This is rule 11 done right.
- **Verify before replace.** `ProjectUpgrade.cpp:130-134` decodes the written candidate and compares it with the original before overwriting.
- **Compile-time `noexcept` enforcement.** `JobSystem.hpp:55` static-asserts that `ParallelFor` bodies are `noexcept`.

**Assets, gameplay, build and games**

- **One kind table with throwing lookups.** `AssetKinds.hpp:19-132` plus `ForEachAssetRef` (`AssetDependencies.cpp:14-40`) replaced five drifted copies.
- **Background load done carefully.** `AssetStore.cpp:189-215, 439-451`: a `noexcept` job, a tracker for the destructor, and a failed submit undone.
- **Mirror copied whole.** Physics `BodyState` is one struct assigned whole (`PhysicsWorld.cpp:310-323, 783, 949`); the CQ-GP-01 drift cannot return.
- **Audio-thread contract stated where it binds.** `AudioMixer.hpp:53-61` (no allocation, no locks), fixed-capacity SPSC queue.
- **One table, both directions.** Win32 key names are built by running every scan code through the translator (`Win32Input.cpp:200-215`).
- **Vendored integrity without trusting line endings.** Git blob IDs in manifests, checked in CI (`scripts/VendorCopy.cmake:9-58`, `scripts/CheckVendored.cmake:14-45`).
- **Robust child processes.** A kill-on-close job object, an explicit inherited-handle list, start suspended (`Win32BuildProcess.cpp:28-153`).
- **Checked reads in game code.** Arena's `FindCraft` logs once and skips (`ArenaSystems.cpp:11-30`); `IsNewBest` is the one rule (`ArenaSystems.hpp:113-117`); entry files only register (`SamplesGame.cpp:19-55`, `ArenaGame.cpp:22-67`).
- **Why-comment in game shader code.** `Wave.hlsl:1-4` explains why the offset depends only on position.
- **Pinned and checked test downloads.** `scripts/FetchTestModels.py` pins one commit and checks every git blob SHA-1 (`FetchTestModels.py:28-30, 129-130, 204-207`) (completeness critic).
- **Clean HLSL style.** 38 tracked shader files have no space-indented lines, no same-line function braces and no trailing whitespace, and DXC runs with `-WX` (`cmake/CompileShader.cmake:20-22`).

## 4. Follow-up of the 2026-11-26 assessment

Status: **fixed**, **partly** (some steps landed), **open** (nothing landed), **regressed** (worse now), **obsolete** (the code it described is gone or out of scope). Where two panels disagreed, the lead's ruling is shown.

| ID | Status | Evidence at cfca9dd | Continues as |
|---|---|---|---|
| CQ-RND-01 | partly | `CheckProgram` throws on an unclassified program (`VulkanContext.cpp:600-604`), routing logs and drops one (`:669-670`). Classification still at eight or more hand-kept sites; 29 programs (enum `ShaderLibrary.hpp:39-46`); the `Programs` table is a positional aggregate with no guard (`ShaderLibrary.cpp:40-70`). | CQ2-RRES-04 |
| CQ-RND-02 | partly | B5 deleted the CPU textured path. `TransformBounds` and `ViewFrustum::Intersects` have no caller (`Visibility.hpp:11-33, 68-82`); orphaned comment `VulkanContext.cpp:944`. | CQ2-RFRAME-09 |
| CQ-RND-03 | partly | Comments now say "Not checked" (`VulkanContext.cpp:534-544`). Interface checks for the overlay and debug-line fragments are still missing. | CQ2-RRES-05 |
| CQ-RND-04 | partly | Whole-array upload when at least half changed (`VulkanGpuScene.cpp:405-407, 567-571`); below half, records are still copied twice (`:488-498, 572-576`). | CQ2-RFRAME-04 |
| CQ-RND-05 | open | Two image barriers per glyph upload region (`VulkanFrameRenderer.cpp:714-745`). | - (rides the next text-upload edit) |
| CQ-RND-06 | fixed (code) | `VulkanClearPass` deleted; named render-graph passes. Doc names not updated: `HotReloadDesign.md:21`, `TextureResources.md:100, 116`. The constructor's length (old steps 2-3) carries on in `VulkanFrameRenderer.cpp:265-392` (128 lines). | CQ2-X-03 (stale docs), CQ2-RFRAME-06 (constructor) |
| CQ-RND-07 | open | `RenderWorld.hpp:23` still says sync cost "grows with changed objects, not scene size"; `ApplyTicks` walks every mesh (`RenderWorld.cpp:233-312`). "M3 features" log (`VulkanContext.cpp:281`). | CQ2-X-03, CQ2-RRES-07, CQ2-RRES-13 |
| CQ-RND-08 | regressed | 9 bindings x 13 views = 117 descriptor writes per frame (`VulkanGpuScene.cpp:581-606`); impact small (static Prepare 0.02 ms in Hall). | CQ2-RFRAME-03 |
| CQ-RND-09 | partly | `DrawChecks.hpp` shared; the throwing `TransformBounds` survives with no caller. | CQ2-RFRAME-09 |
| CQ-RND-10 | regressed | Step 1 partly (`Frame.hlsli`, `Bindless.hlsli` landed; `Shadow.vert.hlsl:8-9` and `ExposureHistogram.comp.hlsl:5` still redeclare). Step 2 open (Scatter literals, Cull bits `Cull.comp.hlsl:31`). Step 3 regressed: `FrameSlots = 2` in five classes. | CQ2-RFRAME-08, CQ2-RLOOK-04, CQ2-RLOOK-10 |
| CQ-RND-11 | open | `GpuScene::Plan`'s byte sum (`VulkanGpuScene.cpp:499-513`) must match `Upload`'s pushes; same in `FrameRenderer::Upload` (`VulkanFrameRenderer.cpp:635-677`). | rides CQ2-RFRAME-06 item 3 |
| CQ-RND-12 | partly | Frame constants out of lit varyings (fixed). One `InterlockedAdd` per visible object per view (`Cull.comp.hlsl:53`), no named hidden/shadow bits. | CQ2-RFRAME-09 (bits); atomics deferred until measured |
| CQ-RND-13 | open | Serial DXC `-MF` pass before every watched compile (`cmake/CompileShader.cmake:9-19`); 29 programs instead of 13; material compiles discard the result. | CQ2-RRES-06 |
| CQ-VK-01 | regressed | Fourth create-info copy (`VulkanFullscreenPipeline.cpp:11-119`); `VulkanColorPipeline` constructor 137 to 194 lines. | CQ2-RRES-03 |
| CQ-VK-02 | partly | New M8 code uses `CheckVulkanResult`. Forwarders `CheckTextureResult`, `CheckSceneResult`; `CheckMeshResult` now dead; re-implementations remain. | CQ2-RRES-02 |
| CQ-VK-03 | fixed | One SPIR-V parser (`ShaderInterface.cpp:97-181`). | - |
| CQ-VK-04 | partly | One `FrameOffsets()` (`LitShaderInterfaces.cpp:11-24`). Vertex widths still apart from formats; `Overlay.hpp:45` asserts only size. | CQ2-RRES-05 |
| CQ-VK-05 | fixed | Fixed sampler set; VMA sub-allocation; bindless capacity checked at selection. | - |
| CQ-VK-06 | partly | Upload batch with timeline retirement landed. 3-argument `std::hypot` per vertex remains (`VulkanMesh.cpp:39`). | CQ2-RRES-09 |
| CQ-VK-07 | regressed | Memory-type search fixed by VMA. Barrier helper 2 to 4 copies; readback still uncached (`VulkanMemory.cpp:25-38`). | CQ2-RRES-02, CQ2-RRES-10 |
| CQ-VK-08 | open | Dead path constructor, `VulkanColorPipeline::Get`, `GetFormat`; `DescriptorIndexing` always true; `DrawIndirectCount` queried and never used. | CQ2-RRES-07, CQ2-RRES-13 |
| CQ-VK-09 | open (scheduled with M4 / AA2-RND-07) | Not platform code: the Vulkan bootstrap every Windows run executes. The Enumerate loop is still copied at `VulkanInstance.cpp:20, 34`, `VulkanSwapchain.cpp:25`, `VulkanPhysicalDevice.cpp:90`; the truthiness test of a `VkResult` is still at `VulkanInstance.cpp:58`, and `:62` treats `VK_INCOMPLETE` as failure. Last touched in `ae4423a` (pre-M6). The old document timed the fix for M4; it did not put the code out of scope. | CQ2-RRES-13 step 2 (enumerate part) |
| CQ-VK-10 | open | Public-for-helpers `Range`/`Pool`; `VulkanContext.hpp:105` whitespace, `:127` missing `<utility>`. | CQ2-RRES-07 step 4 |
| CQ-VK-11 | open | Linear `ReserveResourceSlot`; `CollectResources` per frame and from the asset store too. | CQ2-ASSET-10 |
| CQ-VK-12 | partly | Camera `DrawFrame` overloads gone; `PerspectiveCamera.hpp` and `OrthographicCamera.hpp` still included by `VulkanContext.hpp:11, 14` with no other user. | CQ2-RRES-07 |
| CQ-CORE-01 | open | Three byte-wise DLL hashes on the frame thread per activation (`GameModule.cpp:463, 479`); derived 24-33 ms of the 1.47-1.50 s loop on the Debug host (about 1.3 ms per hash in Release, estimate). The host never hashes the PDB. | CQ2-X-06 (digest) with AA2-HR-06 step 1 |
| CQ-CORE-02 | fixed | `WatchState`; `Watch` 74 lines. | - |
| CQ-CORE-03 | open | `ReloadService.hpp:67-79` still does not say that `Accept`/`Discard`/`Changed` run under the subscription lock (`ReloadService.cpp:359, 452-501`). | - (one comment snippet; rule 9) |
| CQ-CORE-04 | regressed | 30 hand-aligned columns; `GpuPasses` is 12 while SMAA records 13 passes. | CQ2-RFRAME-02 |
| CQ-CORE-05 | regressed | `Application::Run` 444 to 495 lines. | CQ2-CORE-11 |
| CQ-CORE-06 | open | 40 ms poll while any import runs (`ReloadService.cpp:324-327, 384`). | CQ2-CORE-06 |
| CQ-CORE-07 | open | Stale "Development-only", orphaned overlay comment, key list, unmeasured spin claim. | CQ2-CORE-09 |
| CQ-CORE-08 | partly | `GetLastError`, `GetSimulationSeed`, `UserDataService::GetRoot` still dead; the `ParallelFor` part is obsolete (now per frame). | CQ2-CORE-09 |
| CQ-CORE-09 | open | Preview-name vector and two `InputState` copies per frame (`Application.cpp:497, 501, 524`). | CQ2-X-07 |
| CQ-CORE-10 | partly | Console writes moved to the logger thread. Absolute source path per line, unit-buffered `cerr`. | CQ2-X-07 |
| CQ-CORE-11 | regressed | `GameSession::Render` 99 to 191 lines; audio `Update` still runs only on drawable frames. | CQ2-CORE-02, CQ2-GP-04 |
| CQ-CORE-12 | open | Restore pass and second world pass (`Application.cpp:754-761`) outlived B5; not run in the 50k benchmark scenes (no `InterpolateComponent`). | CQ2-X-04 (FD-34 follow-up) |
| CQ-CORE-13 | open | Unnamed 32768 capture limit, one-line ifs in `Files.cpp`, determinism snapshot kept per tick. | - (polish; rides next edit) |
| CQ-CORE-14 | open | Raven3DSmoke compiles its own `GameSession.cpp` (`RavenEngine/CMakeLists.txt:59-69`). | CQ2-BLD-04 (deletion closes it) |
| CQ-CORE-15 | fixed | `ParseUnsigned` (`RavenEngine.cpp:48-56`). | - |
| CQ-CORE-16 | regressed | Six FindAsset-then-TryUseAsset copies (`GameSession.cpp:373-375, 426-428, 439-441, 447-449, 568-570, 625-627`). | CQ2-CORE-02 |
| CQ-DATA-01 | fixed | `AssetKinds` table, `ForEachAssetRef`, expansion helpers. | - (decoder dispatch: CQ2-ASSET-06) |
| CQ-DATA-02 | partly | One `MatchSources`, registration-time rejection. `ComponentSchema::FindField` and `IsSameFieldType` public with test-only or one caller; `ComponentInfo` hand-built three times. | CQ2-DATA-07 |
| CQ-DATA-03 | open | Instantiate maps, labels stored twice, O(field index) `FieldOffset` (`SceneFile.cpp:389-412, 950-1018`). Untracked in `TODO.md`. | CQ2-X-04 |
| CQ-DATA-04 | open | `Acquire` resolves twice, four `weakly_canonical` calls, `Collect` per call; about 800 canonical calls for Sponza (derived). | CQ2-ASSET-02 |
| CQ-DATA-05 | open | Interpolator hash lookups per moving entity; rides AA2-PERF-01. | CQ2-X-04 (FD-34 follow-up) |
| CQ-DATA-06 | open | Four decode copies remain (`AssetStore.cpp:99`, `Image.cpp:133-134`, byte-wise PNG CRC, FBX index copy). | CQ2-ASSET-01, CQ2-ASSET-07 |
| CQ-DATA-07 | open | `SceneFile.cpp` 1,046 to 1,105 lines; text codec inside. Untracked. | CQ2-X-04 |
| CQ-DATA-08 | partly | `AssetResources` and `PngFileWatch` class gone; public `Images::Load` and `ReadEncoded` still dead. | CQ2-ASSET-11 |
| CQ-DATA-09 | regressed | 1 GiB scene limit five times; 1 MiB vs 4 MiB project limit still disagrees; new unnamed copies in `PlayerContent.cpp`, `AssetStore.cpp`, `GltfModel.cpp`. | CQ2-DATA-03, CQ2-ASSET-07 |
| CQ-DATA-10 | dropped 2026-11-26 | Withdrawn in verification as a duplicate of AA2-ECS-02 (`CodeQualityAssessment-2026-11-26.md:27, 1157`); not counted. AA2-ECS-02's fix landed: `RejectHostOwned` (`SceneCommands.cpp:46-77`), `SceneAccess.cpp:38, 67`. | - |
| CQ-DATA-11 | open | A failed journal push sets `MaxBacklog = 0` for every subscriber forever (`Registry.cpp:316-320`). Untracked. | CQ2-X-04 |
| CQ-DATA-12 | partly | Pool re-fetch explained. Third Euler-order copy, double ancestry walk, undocumented tail drop, broken wrap remain. | CQ2-DATA-04, CQ2-DATA-08 |
| CQ-GP-01 | fixed | One `BodyState`, tested by `PhysicsTests.cpp:391-426`. | - |
| CQ-GP-02 | open | `EndContacts` walks every pair per removed ID (`PhysicsWorld.cpp:356-371`). | Physics series P3 (section 10) |
| CQ-GP-03 | open | `erase_if` with `none_of` per pick (`PickWorld.cpp:504-509`); `GetMeshCount` dead. V8's ID image is not a picking source (FD-34), so steps 1-3 can land now. | Physics series S5 |
| CQ-GP-04 | partly | Scene check drift fixed by hand; `IndexOf`/`NoSlot` four copies each. | - (with AA2-PERF-02 step 2) |
| CQ-GP-05 | open | `StepWorld` 188 lines; 0.05 m unnamed; misplaced comment at `:466`. | Physics series P1-P2 |
| CQ-GP-06 | open | Capsule, gravity, offset, motion and Report duplicates; body-limit logged per mover against `Physics.md:59`. | CQ2-GP-02 (gravity), series P2 (limit log) |
| CQ-GP-07 | open | Per-step vectors and `count_if` per step. | Physics series P4, CQ2-X-07 |
| CQ-GP-08 | open | Mutex per contact callback; one `Submit` lock per Jolt job. | CQ2-CORE-05 |
| CQ-GP-09 | open | `Press` 71-line sentinel loop; find-action-by-name four times. | CQ2-GP-07 (with FD-29 gamepad) |
| CQ-GP-10 | open | `StepNanoseconds` written, never read; `<thread>`, `<chrono>`. | Physics series S1, CQ2-GP-08 |
| CQ-GP-11 | open | `InputStream` runtime field loop and virtual count in the loop condition; step 2's per-record byte vector (`FixedGameplayStep.hpp:151-155`) still allocates per stream record. | next contract batch; CQ2-CORE-14 cites step 2 |
| CQ-GP-12 | open | 0.4 m, 0.1 m/s, 0.5 m, 16 MiB, 8 workers, 0.05 m unnamed; no terminal speed. | CQ2-GP-02, series S3-S4 |
| CQ-GP-13 | fixed | `Decompose` rejects instead of throwing (`JoltSupport.hpp:84-90`). | - |
| CQ-MEDIA-01 | partly | One content box (fixed). `Edges` rename skipped in the M6B contract window. | CQ2-ASSET-09 (next contract batch) |
| CQ-MEDIA-02 | open | New Yoga tree per frame without RAII; `Shown` copies; `TextSystem::Prepare` trial deadline passed. | CQ2-ASSET-12; delete `Prepare` |
| CQ-MEDIA-03 | open | Two hash lookups per glyph (`TextSystem.cpp:703-716`). | - |
| CQ-MEDIA-04 | open | Linear sound `Find`; deferred to C8 streaming as planned. | - (C8) |
| CQ-MEDIA-05 | open | Volume and pitch ranges written twice; bus table unchecked (`SoundEvent.cpp:79` positional against `Sound.hpp:13-22`). | - (C8); bus table in CQ2-DATA-10 step 3 |
| CQ-MEDIA-06 | partly | Audio: `Sound.hpp:49` stale, `AudioOutput` destructor redundant. Text/UI: `Stats`, `Lines`, `GetElementCount`, `IsPseudoLocalized`, `Interactive` dead. | CQ2-ASSET-11 (text/UI); audio rides C8 |
| CQ-MEDIA-07 | open | Alignment rule written twice. | - |
| CQ-MEDIA-08 | open | `TextSystem::Shape` 111 lines; `UiContext::Draw` 96 to 103 lines in the fix meant to split it. | CQ2-X-02 |
| CQ-MEDIA-09 | open | `RampLeft`, `frame * 2` without assert. | - (C8) |
| CQ-MEDIA-10 | regressed | Streaming message now three copies (`AudioClip.cpp:97-98, 109-110, 161-162`). | CQ2-GP-06 |
| CQ-MEDIA-11 | open | UI and text tuning literals. | - |
| CQ-MEDIA-12 | partly | Placement failures logged once. Generation failures silent; a throwing `Submit` leaks and hangs `~Impl`. | - (copy `AssetStore::Request`'s undo) |
| CQ-API-01 | partly | Shared `SameFieldType`; four parallel field structs remain. | - |
| CQ-API-02 | open | Static assert and throw text still misdescribe the check. | next contract batch |
| CQ-API-03 | open | Type-erased `TryGet` chain; no ordered view. | - |
| CQ-API-04 | open | Label vocabulary. | next contract batch |
| CQ-API-05 | open | `Single<T>` stamps on reads. Ruling: keep `Single<const T>`; drop the "O(1) Count" step (pools hold every live scene's entities, so it would over-count). | CQ2-GAME-06 (contract batch) |
| CQ-API-06 | open | Defaults-capture-and-throw block duplicated. | next contract batch |
| CQ-API-07 | partly | AssetResources and Collision2D gone; virtual `~Scene`, protected `m_Registry`, unused `<limits>`, value-deduced `Has`/`Remove` remain. | CQ2-DATA-07 |
| CQ-API-08 | open | Space indentation in `Registry.cpp`/`.hpp`, `Entity.hpp`; `Window.hpp` sections. | next contract batch |
| CQ-API-09 | open | `Input.hpp` unchanged. | - (FD-29 gamepad step) |
| CQ-API-10 | open | `Normalize` throws; the guard was copied twice more, one copy drifted into a crash. | CQ2-CORE-01, CQ2-DATA-09 |
| CQ-API-11 | open | `Find` builds a string; no transparent hash. | next contract batch |
| CQ-API-12 | open | Samples `ActiveCamera` copy still ignores the host rule. | - |
| CQ-API-13 | open | `UiContext::End` tolerates an empty stack silently (`UiContext.cpp:372-376`). Step 1 (log once) is a one-file snippet now. | - |
| CQ-API-14 | open | Dead inline `ECS::GetCameraView` in the game PCH. | next contract batch |
| CQ-BLD-01 | partly | Folder-list bug fixed; other duplicates remain; `live()` 234 to 270 lines. | CQ2-BLD-06 |
| CQ-BLD-02 | open (worse) | PDBs 13.9 to 22-24 MB, hashed once per no-op check and twice per rebuild. | CQ2-BLD-03 |
| CQ-BLD-03 | open | Child glob verification every reload; same-count swap gap. | CQ2-BLD-03 |
| CQ-BLD-04 | open (grew) | Windows.h settings in eight files (one, `Win32DirectoryWatch.cpp:3-5`, sets only a guarded `NOMINMAX`, a drift) plus two bare includes (`Win32Diagnostics.cpp:4`, `Win32Random.cpp:3`). | CQ2-BLD-08 |
| CQ-BLD-05 | partly | Audio libraries via `raven_third_party`; msdf checked; Yoga unchecked; readers duplicated in eight pairs (ICU included). | CQ2-BLD-05 |
| CQ-BLD-06 | open | Literal `icudt79l.dat` in two places. | - |
| CQ-BLD-07 | open (worse) | Always-run staging, now about 157 MiB in 405 files, 241-283 ms Debug and 576-612 ms Release recorded. It was timed "later" in 2026-11-26, so no schedule was broken. | CQ2-BLD-02 |
| CQ-BLD-08 | partly | Screens part fixed; `Win32Window::WindowProc` 141 lines unchanged. | - (next `Win32Window` edit) |
| CQ-BLD-09 | partly | Fallbacks throw like Win32. Raw owning `BuildProcess*`, implicit stop handle remain. | - |
| CQ-BLD-10 | obsolete for now | Deferred to M4 under the Windows-first rule. | - |
| CQ-BLD-11 | partly | `#pragma warning` gone; "sample" comments and index-walked lists remain. | CQ2-BLD-12 |
| CQ-BLD-12 | partly | Tested SDKs recorded. Scope now Windows only: one SDK version value in `windows.yml`, a version floor in `find_package(Vulkan)`. `linux.yml` is not touched. | CQ2-BLD-12 |
| CQ-GAME-01 | fixed | `FindCraft`, checked reads everywhere in game code. | - |
| CQ-GAME-02 | fixed | One `IsNewBest`. | - |
| CQ-GAME-03 | open (larger measured workload) | Rotor loop still in puzzle code, unchanged; FD-27 added the every-object benchmark case, where 0.5 ms was reported (most likely the ignored probe's timing). | CQ2-GAME-01 |
| CQ-GAME-04 | open | Dead `Register<>` lists (Arena's drifted), `First`/`ActiveCamera`/`Pose` copies. | - |
| CQ-GAME-05 | fixed | Action-name constants. | - |
| CQ-GAME-06 | partly | Samples split per object. `UpdateInteraction` 104 lines remains. | CQ2-GAME-01, CQ2-GAME-09 |
| CQ-GAME-07 | partly | `FallOutZ` named. Arena tuning items dropped (Arena feel is out of scope); Samples items continue. | CQ2-GAME-08 |
| CQ-GAME-08 | partly | Private include directory added; two include styles; headers narrate finished rewrites. | CQ2-GAME-05 |
| CQ-GAME-09 | open | Duplicate benchmark helpers; `RunSize` 238 lines. | CQ2-GAME-02 |
| CQ-GAME-10 | partly | `UvGrid` named once, still literal twice; Arena clip IDs twice. | CQ2-GAME-03 |
| CQ-GAME-11 | fixed | One `EndRun` with `FallOutZ`. | - |
| CQ-X-01 | regressed | Four of its ten sites fixed; new divergences written after rule 1. | CQ2-X-01 |
| CQ-X-02 | regressed | New byte-wise FNV in `GltfModel.cpp:429-437`; persisted and in-memory hashes still one family. | CQ2-X-06 |
| CQ-X-03 | regressed | Only the lowercase-extension copy is gone (one `tolower` site left, `AssetKinds.hpp:118`). The barrier helper went from 2 to 4 copies, FindAsset-then-TryUseAsset from 5 to 6, Windows.h settings from 6 to 8; `IndexOf` (four files) with its own `NoSlot`, `First<T>` in both games and the FNV prime in seven files remain. New path-text copies are a new finding. | CQ2-X-01, CQ2-RRES-02, CQ2-CORE-02, CQ2-BLD-08, CQ2-X-06, CQ2-DATA-03 |
| CQ-X-04 | open | Stale comments in every area, several now hiding defects. | CQ2-X-03 |
| CQ-X-05 | regressed | Long functions grew in every area. | CQ2-X-02 |
| CQ-X-06 | open | Per-frame and per-step allocations remain; new ones in post-rule code. | CQ2-X-07 |
| CQ-X-07 | regressed | New designer-visible literals in lighting, local lights, materials and the glTF importer. | CQ2-RLOOK-18 |
| CQ-X-08 | partly | M6B contract window landed its deletions; Host include root, `StableHash` rename, whitespace and API additions did not. M7 added host-only `LogSession` to a hashed header. | CQ2-CORE-08, section 10 contract batch |
| CQ-X-09 | partly | `Physics.md` friction fixed; `InteractionGame.md:78`, `TextureResources.md:73` (Courtyard), `ECSDesign.md` benchmark rows, `TODO.md:23` stale. | CQ2-X-03 |

Counts over 123 findings (plus the dropped CQ-DATA-10): 12 fixed, 33 partly, 62 open (four of them noted as worse, grown or larger), 15 regressed, 1 obsolete for now (M4 work). The verification round corrected CQ-X-03 (was "fixed"), CQ-VK-09 (was "obsolete"), CQ-DATA-10 (was counted as fixed), CQ-RND-06 (doc part not landed) and CQ-BLD-04 (eight files, not seven).

**Still open and mattering most.**

- The skipped "before M6B / before B4 / with B5" items whose inputs grew: CQ-BLD-02/03 (now CQ2-BLD-03), AA2-HR-04 (CQ2-CORE-06), AA2-PERF-05 (CQ2-CORE-05), CQ-CORE-12. CQ-BLD-07 (CQ2-BLD-02) was timed "later" but its input grew too. None is in `TODO.md` (CQ2-X-04).
- CQ-RND-01, CQ-VK-01 and CQ-VK-07: the renderer's registries and helpers, which V7 and V8 will copy again unless they are consolidated first.
- CQ-GAME-03: the rotor loop, reported at 0.5 ms on the benchmark-only 50k all-moving path (most likely the out-of-app probe's figure).
- CQ-API-10: the throwing `Normalize`, whose copied guard has now drifted into a crash.
- CQ-DATA-03, CQ-DATA-07 and CQ-DATA-11: the scene load path and the journal, untracked since 2026-11-26.

## 5. Compliance with docs/CodingRules.md

New code since `1633f31` was checked rule by rule. "Worked" means the rule shows up in new code as intended.

| Rule | How new code does | Violating sites (new code unless marked) | Covered by |
|---|---|---|---|
| 1. One fact, one place | **Violated in every area.** Rule 1 names "a barrier" helper; two of the four copies were written after it. | Barrier helper: `VulkanLights.cpp:34-48`, `VulkanReadbackCompute.cpp:15-29` (plus older `VulkanGpuScene.cpp:55-70`, `VulkanMesh.cpp:144-159`). `FrameSlots = 2` five times (four after the rules). `GpuPasses[12]` vs a 13-pass SMAA graph. Cluster scale and bias computed in `VulkanDrawQueue.cpp:102-105` and never read (`VulkanFrameRenderer.cpp:618-627` overwrites it). `casterFor` twice. Environment push offsets as literals (`VulkanContext.cpp:570, 573`). BRDF and equirect math twice. C++/HLSL limit tables untied. Kelvin range four times with two designer-visible behaviors. Bindless binding literal seven times. Program classification at eight or more sites. File limits five to seven times. Project settings written by two hand writers that already format differently. Four hand-copied `raven-*` line readers (`ContentIndex.cpp:86-154`, `MaterialFile.cpp:50-171`, `SoundEvent.cpp:24-135`, `SceneProject.cpp:49-65, 115-192`). Vulkan device features in three hand-synced lists (`VulkanPhysicalDevice.cpp:43-87, 223-254`, `VulkanDevice.cpp:62-81`). glTF vs FBX welders and limits. Vendored version readers in eight pairs. Benchmark IDs in five places plus a script. Lease lookup six times. Log/crash/user-data rotation three times. | CQ2-X-01 and the per-area findings it lists, CQ2-DATA-10, CQ2-RRES-13 |
| 2. Mirrors copy whole | **Mostly violated in new code; one exemplar.** | `VulkanFrameRenderer::Pipelines` hand-copied eight ways (`VulkanFrameRenderer.cpp:165-169, 287-300, 587-598`). `RenderWorldSync::Rebuild` resets about 30 fields by hand (`RenderWorld.cpp:60-92`). `VulkanEnvironment` key copies `Inputs` into `float[10]` (`VulkanEnvironment.cpp:294-295, 358`). `SceneLook` filled by nine hand-copied fields (`GameSession.cpp:556-564`; rule 2 in spirit only, since the copy converts types). Worked: `BodyState` (`PhysicsWorld.cpp:310-323`). (The collider-view flag split between `PhysicsWorld` and its rebuilt `Impl`, CQ2-GP-09, is a lifetime split rather than a mirror.) | CQ2-RFRAME-05, -11, CQ2-RLOOK-06, CQ2-CORE-02 |
| 3. Comments change with behavior | **Violated; several stale comments now hide defects.** | `DebugLine.vert.hlsl:25-27` (forward-Z after reverse-Z), `VulkanRenderGraph.cpp:226-227` (wrong merge rule), `VulkanReadbackCompute.hpp:50-51` / `VulkanDepthRange.hpp:43-45` (promise "empty"), `Log.hpp:30-32` (log "up to the crash"), `Win32Diagnostics.cpp:19-21` and `ReleaseDesign.md:119` (corrupt heap), `JobSystem.hpp:18-27`, `CharacterMovers.cpp:65` (mislabels game settings as engine-written; the code is correct), `RenderingContentDesign.md:509` (scan reads node names only; false for glTF), `ContentIndex.cpp:441-443` (describes only the sidecar-versus-sidecar case), `RenderWorldState.hpp:37, 53, 57`, `VulkanToneMapPipeline.hpp:11-14`, `ContentIndex.cpp:29, 124`, `Ui.hpp:93-96` (Font/Weight), `SampleComponents.hpp:92`, `TODO.md:23` (broken smoke). (`Assert.hpp:10-11` and `DataError.hpp:9-10` were withdrawn in verification: the abort path does write a report, and `DataError.hpp` promises only that the process ends.) | CQ2-X-03 and the findings it lists |
| 4. Persisted values marked | **Worked for components** (`FieldKind`, pinned enums in `LocalLightComponent.hpp:9`, `CameraComponent.hpp:31`). **Violated for asset identity and file headers.** | `DeriveAssetId` and its prefixes (`ContentIndex.cpp:189-312`, declaration `ContentIndex.hpp:76-78`), model name paths (`GltfModel.cpp:157-162, 226-233`, `FbxMesh.cpp:68-112`), sidecar part names cut at the first `#` on read (`ContentIndex.cpp:96-97, 136`), saved key-binding keys (`InputBindingsFile.cpp:21-31, 58`), persisted bus names matched by position (`SoundEvent.cpp:79`), `ReadSceneFileId` offsets (`SceneFile.cpp:496-511`), user-data header (`UserData.cpp:21-30`), script-written sidecars (`FetchTestModels.py:156, 186`). | CQ2-ASSET-03, CQ2-ASSET-15, CQ2-GP-10, CQ2-DATA-10, CQ2-DATA-08, CQ2-CORE-13, CQ2-BLD-12 |
| 5. Check before dereferencing | **Worked in game code** (no `TryGet(...)->` in `Games/*/Source`). Violated in the reference tool, and in spirit by engine code that reads scene data with throwing math. | `SampleSceneBuilder.cpp:147, 155, 176, 190, 245`. Engine: `GameSession.cpp:603-606` (throwing `Normalize` on scene data). | CQ2-GAME-07, CQ2-CORE-01 |
| 6. Name tuning | **Mixed.** New C++ in VulkanEnvironment, VulkanLights, ShadowCascades, Log and Win32Diagnostics names its constants. Shaders, local-light limits and tools do not. | Local-light limits (`GameSession.cpp:591-597`), shadow margins (`Material.hlsli:341, 382, 470, 496`, `ShadowCascades.cpp:268`, the `4.0f` texels inside `VulkanLights.cpp:26`), `GpuPasses` 12, `WastedValues > 1024` (`RenderWorld.cpp:506`), clear color and 6500 K (`VulkanFrameRenderer.cpp:449, 534`), DebugLine 0.0002, sky clamps (`Image.cpp:199`), read backoff 200/2000 ms (`SceneSession.cpp:237-238`), camera tuning in Samples. | CQ2-RLOOK-09, -18, CQ2-RFRAME-02, CQ2-DATA-04, CQ2-GAME-08 |
| 7. Work rides with its step | **Violated in every area.** Functions grew, or were written, past the ~80-line limit after the rules were adopted (`28ba14a`). | Grew after the rules: `Application::Run` 481 to 495, `GameSession::Render` 113 to 191, `UpdateWorldTransforms` 84 to 152, `VulkanColorPipeline` ctor 137 to 194, `VulkanTexture` ctor 141 to 169, `DrawFrameWithView` 67 to 124, `ApplyShaderReloads` 74 to 109, `SceneProject::Decode` 101 to 169, `GpuScene::Plan` 63 to 135, `VulkanGpuScene::RecordPrepare` 57 to 125, `CreateBenchmark` 58 to 100, `live()` 234 to 269. Written already long: `BuildGraph` 133, frame renderer constructor 128, `RenderGraph::Execute` 118, `BuildMaterial` 102, `ScanContent` 158, `CreateHall` 132, `VulkanLights::Upload` 128, `ComputeShadowCascades` 160, `RavenLocalLights` 99. (Unchanged since the rules and carried over, not new breaches: `StepWorld` 188, `UiContext::Draw` 103, `TextSystem::Shape` 111, `SceneSession::Update` 103, `RunSize` 238.) "With B5" deletion skipped (CQ-CORE-12). | CQ2-X-02, CQ2-X-04 |
| 8. Hot paths allocate only to grow | **Mixed.** `VulkanLights::Upload`, `VulkanUploadBatch`, the logger and `m_LocalLights` reuse buffers. New per-frame allocations are not in the AA2-PERF-09 inventory. | `RenderWorld.cpp:225-229, 291` (FollowUps), `Scene.cpp:657, 668-669`, `UpdateMaterialPipelines` three vectors per frame (`VulkanContext.cpp:805-810`), `VulkanRenderGraph.cpp:305, 380`, `RingOffsets::Uploads`, `UiContext.cpp:189-213` (UiText), per fixed step `FixedGameplayStep.hpp:105-110` (`m_Running = {}`), per phase end `SceneCommands.cpp:104-108` (`std::exchange` of four buffers), Arena `InIdOrder` and `RunRecordSystem`. Not per frame: `VulkanEnvironment.cpp:169` allocates per environment rebuild (per frame only while the sun or sky changes). | CQ2-X-07, CQ2-RFRAME-12, CQ2-DATA-01, CQ2-ASSET-12, CQ2-GAME-06, CQ2-CORE-14 |
| 9. Callback contracts, true `noexcept` | **Mostly worked** (RenderWorld run lambda, `RunLoad`, `WriteLog`, `ReleaseElement`). Gaps at third-party seams; the rule's wording and the Jolt "allocation failure terminates" policy disagree. | `JoltJobs.cpp:21-69` overrides, `MiniaudioDevice.cpp:96, 104`, `VulkanDebugMessenger.cpp:13-27`, crash writer `ShowMessage` outside its `try` (`Win32Diagnostics.cpp:225-226`), `SetSimulationPaused` logs unwrapped (`GameSession.cpp:234-239`), `noexcept` contact listeners that `push_back`. | CQ2-X-05 |
| 10. Batch contract-hashed edits | **Mostly worked** (public edits landed inside milestone commits). Gaps: FD-27 changed `Scene.hpp` outside a window; M7 put host-only `LogSession` into the game-PCH `Log.hpp`; the `Edges` rename was dropped from its window. | `Log.hpp:24-53`, `Scene.hpp:72`, `Ui.hpp:46-52`. | CQ2-CORE-08, section 10 contract batch |
| 11. Registration rejects ambiguity | **Worked** (unclassified shader programs throw, `AddPass` rejects undeclared images, field aliases, input contexts). Gaps: the shader `Programs` table is positional and unchecked; `AssetKinds` has no uniqueness check; the frame renderer copies a compiled graph into a trace that cannot hold all its passes; `ReadMaterialParameters` takes the first block it finds; input context names may contain the `/` that the saved-bindings key splits on. | `ShaderLibrary.cpp:40-70`, `AssetKinds.hpp:55-70`, `VulkanFrameRenderer.cpp:999-1004`, `ShaderInterface.cpp:455-476`, `InputRouter.cpp:35-45`. | CQ2-RRES-04, CQ2-ASSET-06, CQ2-RFRAME-02, CQ2-RRES-05, CQ2-GP-10 |

**Summary.** Rules 2 (in physics), 4 (for components), 9 and 11 visibly shaped new code. Rules 1, 3 and 7, the three rules about keeping code reviewable, did not; rule 4 also missed every persisted text key outside components (part names, binding keys, bus names). The reason is process: nothing in the step checklist asks a reviewer to check them. Section 9 proposes that check.

## 6. Hot-path map

Measurements are on the minimum-spec laptop (i7-12700H, RTX 3070 Ti Laptop) at 2560x1440 unless noted.

**Per frame, CPU (main thread unless noted)**

| Path | File:line | Cost class | Recorded | Findings |
|---|---|---|---|---|
| Host frame loop | `Application.cpp:481-790` | O(1) plus two `InputState` copies and a preview-name vector | not recorded; estimate a few us | CQ2-X-07, CQ2-CORE-11 |
| Game Update (Samples rotor loop) | `Interaction.cpp:96-114` | O(rotors), three `std::remainder` each; 50k rotors only in the benchmark's "all" mode (10k in the default scattered mode) | 0.5 ms at 50k all moving (`RenderingContentDesign.md:591`), most likely the ignored probe's out-of-app timing (`:556`); game Update is inside CPU preparation | CQ2-GAME-01 |
| World pass (job system) | `Scene.cpp:528-679` | O(all nodes), two sparse lookups each | 0.67-0.73 ms (p50), 0.93-1.02 ms (p95) at 50k all moving (`RenderingContentDesign.md:584-589`) | CQ2-DATA-01 |
| Interpolation Restore and second world pass | `Application.cpp:754-761` | O(interpolated) plus a full pass | not recorded; absent from the 50k benchmark scenes | CQ2-X-04 (FD-34 follow-up) |
| Render-world sync (job system) | `RenderWorld.cpp:216-313, 772-788` | O(all meshes) in 1,024-entity runs | 0.53-0.54 ms (p50), 0.66-0.70 ms (p95) at 50k all moving | CQ2-RFRAME-12, CQ-RND-07 |
| `GameSession::Render` (camera, look, local-light gather) | `GameSession.cpp:520-710` | O(local lights) | not recorded; small | CQ2-CORE-01, -02 |
| GPU-scene `Plan` and `Upload` | `VulkanGpuScene.cpp:381-607` | O(groups); whole-array memcpy of 6.4 MB at 50k all moving; 117 descriptor writes | not recorded for the 50k all-moving runs (`record_submit_ns` is reported by the script and recorded for the 10k-sprite scene, `RenderingContentDesign.md:385`; it also includes command recording) | CQ2-RFRAME-03, -04 |
| Material pipelines publish | `VulkanContext.cpp:799-862` | three vectors per frame; counted in CPU preparation but in no stage column | not recorded | CQ2-RFRAME-12 |
| Lights upload | `VulkanLights.cpp:164-291` | O(lights), buffers reused | inside CPU preparation | CQ2-RLOOK-07 |
| Asset reload polling | `AssetStore.cpp:492-542` | O(cached assets) plus a renderer slot walk done twice per frame | not recorded; estimate 10-20 us at 200 assets | CQ2-ASSET-10 |
| UI and text | `UiContext.cpp:254-574` (FilterInput `:254`, BeginFrame `:291`, Layout `:424-470`, Draw `:472-574`), `TextSystem.cpp:681-734` | O(elements), O(glyphs) | UI 0.117-0.288 ms (p95) (`GameServicesDesign.md:624-630`) | CQ2-ASSET-12 |
| **Total CPU preparation** | | | M7, 50k all moving, no lights: 2.59-2.65 ms (p95); FD-27: 2.74-2.88 ms (p95); V6 field, every object moving with 256 lights (8 shadowed): 3.0-3.7 ms (p95) against the 3.5 ms budget (a different scene from M7's, so not like for like) | CQ2-RFRAME-04 |

**Per frame, GPU passes at 1440p** (50k field unless noted; `VisualQualityDesign.md` step records)

| Pass | Recorded | Findings |
|---|---|---|
| Prepare (copy, scatter, cull per view) | 0.63-0.65 ms (1 view), 0.81-0.82 ms (13 views); about 15 us per extra view (derived); Hall 0.02 ms | CQ2-RFRAME-03, -04 |
| Lights (clusters) | 0.21 ms at 256 lights; derived about 0.84 ms at 1,024 | CQ2-RLOOK-13 |
| Environment | 0 when the sky is still; 0.5 ms per computed-sky rebuild; re-baked needlessly by full-screen shader reloads | CQ2-RRES-04 |
| Shadows (4 cascades) / local shadows | 0.67-1.08 ms / 0.12-0.13 ms | CQ2-RLOOK-09, CQ2-RRES-12 |
| Depth prepass | 2.34-2.47 ms (field), 0.28-0.32 ms (Overlook) | CQ2-RLOOK-03 |
| Scene | 3.19-3.35 ms (field), 1.86-2.32 ms (Hall), 1.12-1.23 ms (Overlook) | CQ2-RLOOK-07, -08 |
| Exposure, depth range | not split out in the docs | CQ2-RFRAME-01, -10 |
| Temporal / SMAA / tone map | 0.29-0.32 ms / 0.08+0.24+0.10 ms / 0.09 ms | CQ2-RFRAME-01, -02 |
| **Total** | field 8.48-8.67 ms GPU (107-110 FPS); Hall 2.69-3.14 ms; Overlook 2.35-2.41 ms. Floor: 16.6 ms. | |

**Per fixed step**

| Path | File:line | Recorded | Findings |
|---|---|---|---|
| `GameModule::RunPhase` | `GameModule.cpp:417-454` | derived 2-6 us per frame for map lookups | CQ2-CORE-10 |
| Physics step | `PhysicsWorld.cpp:1002-1206` | 1.0/1.6 ms mean/p95 at 1,000 bodies (Release); 3.4/6.1 ms Debug | physics series (section 10) |
| Character movers | `CharacterMovers.cpp:444-596` | 0.12/0.70/3.1 ms at 10/100/500 Release (`GameServicesDesign.md:531-535`); 0.52/7.7/45.3 ms Debug | CQ2-GP-01, -02 |
| Determinism check, per tick | `Application.cpp:228-260` | about 23 s for the Debug CTest | CQ2-GP-05, CQ2-GAME-06 |
| Fixed-step input and stream records | `FixedGameplayStep.hpp:94-110, 151-155` (via `Application.cpp:593, 609`) | not recorded; estimate a few allocations per step plus one per stream record | CQ2-CORE-14 |
| Scene commands at each phase end | `SceneCommands.cpp:97-108` (via `GameSession.cpp:399-402`) | not recorded; returns early with no commands | CQ2-CORE-14 |

**Per reload (development)**

| Path | Recorded | Findings |
|---|---|---|
| Game edit loop | 1.47-1.50 s Debug on 2026-11-25 (`GameServicesDesign.md:267, 1007-1009`, before the CMake 3.28 floor turned module scanning on) and 1.45-1.47 s on 2026-11-27 (`HotReloadDesign.md:297`, with scanning); module scan per file 322-363 ms plus a 147 ms collate in a full child rebuild log; output hashing derived 98-180 ms per Debug rebuild; DLL stamps derived 24-33 ms (Debug host) | CQ2-BLD-01, -03, CQ2-X-06 |
| Engine shader save to visible | 212-286 ms against 300 ms; 29 programs | CQ2-RRES-04, -06 |
| Material shader save to visible | 238 ms; offset material derived about 340 ms | CQ2-RRES-06 |
| Full-screen shader edit | pipelines 0.1-0.7 ms per group warm (`RenderingContentDesign.md:540`); plus a needless environment re-bake | CQ2-RRES-04 |
| Model or texture save | FBX/PNG reload frames 33.6/35.5 ms Debug (small files); Sponza unmeasured | CQ2-ASSET-01, -05, -13 |
| Any content save (scene saves included) | project republish: full content rescan with glTF reparse (about 29.6 MB of glTF data parsed twice) plus two main-thread walks | CQ2-ASSET-04, CQ2-DATA-06 |
| Reload audit, every 2 s | re-reads every input (owner decision D3 A) and re-walks the content tree; derived about 60 MB resident and copied per audit for Sponza (103 copies of `Sponza.gltf` plus its textures) | CQ2-CORE-06 |

**Per load and per build**

| Path | Recorded | Findings |
|---|---|---|
| 100k scene load | 0.66 s; decode 33 ms, instantiate 600 ms, first world update 25 ms at 200k entities (`DataModelDesign.md:692`) | CQ2-X-04 (CQ-DATA-03), CQ2-DATA-05 |
| Sponza / Materials / Overlook load | **never recorded** (no load-time budget; V10 measures Overlook and Hall frame times) | CQ2-ASSET-01, -02 |
| Host edit build | `.ninja_log`: 3.77 s for a five-file edit, of which about 1.12 s ran before the first compile (verify_globs 33-94 ms, staging 127-368 ms, scans 259-314 ms per file, a 394 ms collate; scan plus collate about 0.6-0.72 s of wall time) | CQ2-BLD-01, -02 |
| Content staging per build | 241-283 ms Debug, 576-612 ms Release; all on the critical path (staging ends at 368 ms, the first RavenCore scan starts at 369 ms) | CQ2-BLD-02 |

## 7. Findings by area

Each finding is self-contained. "Sources" names the panelist finding IDs that were merged into it. Steps are numbered snippets of one to three files. Remaining M8 steps (`docs/VisualQualityDesign.md` section 7): **V7** (GTAO, height fog), **V8** (bloom, decals in the clustered lists, outlines from an object-ID pass), **V10** (quality settings, lighting guide, exit check). V9 has landed.

### 7.1 RFRAME: frame path, render graph, GPU scene

#### CQ2-RFRAME-01 The render graph merges a read in a new shader stage without a barrier, so fragment reads of scene color and depth have no dependency on the compute-visible write

- **Severity:** high
- **Category:** correctness (missing synchronization) behind a misleading comment
- **Frequency:** per frame, every anti-aliasing mode (also on frames where Exposure records nothing)
- **Rule:** 3
- **Sources:** RFRAME-1; endorsed by RLOOK, RRES, BLD, ASSET; challenged on evidence by GP and GAME
- **Evidence:**
  - `VulkanRenderGraph.cpp:226-233`: when the layout is unchanged and neither use writes, `Transition` ORs the stages into the state and emits no barrier; the comment says "Reads after reads in the same layout need no barrier". `:252` then sets `state = next`. Execute derives the read stage from the declared read: COMPUTE for Compute, FRAGMENT otherwise (`:295-304`).
  - Scene color: Scene writes it (`VulkanFrameRenderer.cpp:460-462`); Exposure always declares a Compute read of it (`:465`), even when it returns early for a manual camera (`:469-470`). That barrier goes COLOR_ATTACHMENT_OUTPUT/COLOR_WRITE to COMPUTE/SAMPLED_READ with the layout change to SHADER_READ_ONLY. The later Fragment reads merge with no barrier: Temporal `:491`, Tone map `:502`, no-AA Output `:523`.
  - Scene depth: Depth and Scene write it (`:454-462`); Depth range declares a Compute read (`:477`), and Temporal's Fragment read of depth (`:492`) merges the same way.
  - Nothing else chains execution to FRAGMENT: `VulkanReadbackCompute::Record`, which both Exposure and Depth range wrap (`VulkanExposure.hpp:46`, `VulkanDepthRange.hpp:48`), emits only COPY to COMPUTE, COMPUTE to COPY and COPY to HOST memory barriers (`VulkanReadbackCompute.cpp:203-218`), and the other barriers in `Renderer/Vulkan` sit in Prepare, uploads or textures, all before Scene.
  - Not affected: the SMAA Output (`:518-520`) and TAA Output (`:494`) reads, whose inputs are written by the preceding pass and so get a barrier.
- **Why it matters:** the image memory barrier's visibility covers only its destination stages, so by the Vulkan rules the fragment sampled reads, and the layout transition before them, are unordered against the attachment writes: a data race every frame on the image players see. No corruption has been observed on the laptop; that is not evidence of safety. Any V7 or V8 pass with a fragment read of scene depth (a fragment GTAO, height fog) or of scene color would merge after Depth range's or Exposure's compute read and inherit the gap. Fix cost: one extra image barrier per frame with SMAA or no AA (scene color) and two with TAA (scene color and depth) (derived; negligible GPU time), or none with the Compile-time option below.
- **Fix:**
  1. Record a "before" run in TAA, SMAA and no AA with automatic exposure once CQ2-BLD-13 can prove the layer catches a removed barrier. Do not let this step hold the fix past V7: the defect is established from the specification and the code, not from validation output.
  2. `VulkanRenderGraph.cpp` only: merge only when the layout is the same, neither use writes, the image is not discarded, and `(next.Stages & ~state.Stages) == 0 && (next.Access & ~state.Access) == 0`. Otherwise emit a same-layout barrier with source `state.Stages`, source access NONE, destination `next.Stages`/`next.Access`, and OR `next` into the state instead of replacing it. This is standard barrier chaining: the second barrier's execution dependency chains through the first, and its visibility operation makes the already-available writes visible to the new stage. Rewrite the comment to state this rule. Separate Stages and Access masks are exact only while every graph read shares one access type (today all are SHADER_SAMPLED_READ); say so in the comment. Equally small alternative, adding zero barriers: since the graph is static, `Compile` ORs every later same-layout reader's stages into the first read barrier's destination. The implementer picks one; record the choice as delegated.
  3. Record the "after" run in `VisualQualityDesign.md`.
- **Effort:** S
- **Timing:** now, before V7
- **Overlaps:** CQ2-RRES-01 (same validation run), CQ2-BLD-13
- **Panel discussion:** GP and GAME showed that the "synchronization validation would report it" evidence was unproven: the live check enables sync validation, and the no-AA graph (Exposure compute read, then Output fragment read) has already run clean under it (`Test-Windows3DLive.py:196-200, 243`). BLD added that the validated run uses manual exposure and no TAA, so the depth path never ran. The lead keeps **high** on the spec argument and V7's GTAO, and rules that the record must claim no validation evidence until CQ2-BLD-13 proves the layer catches a removed barrier. The simpler subset rule (RFRAME, RLOOK, RRES agree) replaces the original "Visible mask" design.
- **Verification:** confirmed with corrections; severity high -> high because the fragment reads race the attachment writes every frame by the Vulkan rules, behind a wrong comment in the code every future pass's synchronization goes through. Corrected: category, the per-mode barrier count, the unverified "conservative NVIDIA driver" claim, and V7's exposure (GTAO is not specified as compute).

#### CQ2-RFRAME-02 The frame trace keeps 12 GPU-pass slots, but the SMAA graph records 13 passes, so the Output pass time is dropped silently

- **Severity:** medium
- **Category:** slop (duplicated limit with a silent drop)
- **Frequency:** per traced frame in SMAA mode (13 passes) today; TAA (11) and no AA (10) fit until V7 adds passes (TAA plus GTAO and fog would be 13)
- **Rule:** 1, 3, 6, 11
- **Sources:** RFRAME-2, CORE-3 (merged); CQ-CORE-04
- **Evidence:** `FrameTrace.hpp:36-38` `std::array<double, 12> GpuPasses`; `VulkanFrameRenderer.cpp:416-524` always adds 9 passes (Prepare, Lights, Environment, Shadows, Local shadows, Depth, Scene, Exposure, Depth range), plus 2 for TAA, 4 for SMAA and 1 for no AA; `Compile` at `:525`. `VulkanRenderGraph.cpp:196, 262` time every pass and `:389-390` reads them all. `VulkanFrameRenderer.cpp:999-1004` adds every pass to `metrics->Gpu` but drops index 12 and above without a message (`:1002-1003`). `VulkanFrameRenderer.hpp:38-49` says "up to twelve passes", omits SMAA's extra passes and has broken line wrapping (`:44-48`); `Application.cpp:794-813` hand-aligns 30 named columns plus 12 pass columns. History: the base graph had 6 passes at `f5c5be4` (SMAA 10), 8 at `adcce4f` (SMAA exactly 12) and 9 at `cfca9dd` (SMAA 13), so the overflow began with the depth prepass in the last commit.
- **Why it matters:** SMAA's Output pass (neighbourhood blend and overlay) has no column today, and after V7 the TAA graph loses its last passes too. No recorded measurement has lost a column yet: the light-cost trim was measured with TAA, and the SMAA per-pass numbers in the V9 record predate the extra passes. The frame's GPU total, which the V10 judgment uses (`VisualQualityDesign.md:437`), stays correct (`VulkanFrameRenderer.cpp:1001`); `scripts/Benchmark-Windows3D.py:74` only parses the per-pass columns and no script analyses them. The cost is lost diagnostic columns, not frame time.
- **Fix:**
  1. `FrameTrace.hpp`: `inline constexpr std::size_t MaxTimedPasses = 32;` with the reason "headroom for V7/V8 passes; 256 bytes per sample"; size `GpuPasses` with it.
  2. `VulkanFrameRenderer.cpp`, right after `graph.Compile()` (the one place that copies into `GpuPasses`): throw `std::logic_error` naming the pass count when it exceeds `MaxTimedPasses` (rule 11). Delete the silent drop at `:1002`. The generic `VulkanRenderGraph` stays free of the trace's layout (alternatively, the graph takes an optional capacity).
  3. `VulkanFrameRenderer.hpp:38-49`: replace the count and list with a pointer to `BuildGraph`.
  4. Later, with CQ2-CORE-11 step 2: one constexpr `{name, accessor}` column table in a new `FrameTrace.cpp` drives both the CSV header and the rows (CQ-CORE-04).
- **Effort:** S
- **Timing:** steps 1-3 now (before V7); step 4 with CQ2-CORE-11
- **Overlaps:** CQ-CORE-04, AA2-PERF-06
- **Panel discussion:** CORE owns the constant (Core must not include Vulkan); RFRAME owns the check. RFRAME raised the capacity from 24 to 32 because graph images are single-mip (`VulkanRenderGraph.cpp:144, 158`). The verifier noted that the Environment pass already records a multi-level mip build inside one graph pass, so bloom as one compute pass with its own mip images is the established pattern and needs no graph mip support; 32 is headroom, not a pass-count prediction.
- **Verification:** confirmed with corrections; severity high -> medium because only the per-pass diagnostic column is lost, in one non-default mode, with no frame cost and a correct GPU total. Corrected: the overflow began at `cfca9dd` and no recorded measurement lost a column; the check moves out of the generic graph into the frame renderer.

#### CQ2-RFRAME-03 Static frames repeat per-view GPU-scene work: 117 descriptor writes, a readback copy and a whole-array previous-transform copy every frame

- **Severity:** low
- **Category:** slow (redundant work)
- **Frequency:** per frame, per reserved view (13)
- **Rule:** 8
- **Sources:** RFRAME-3; CQ-RND-08
- **Evidence:** `VulkanGpuScene.cpp:581-606` writes 9 bindings for each of 13 views (`VulkanFrameRenderer.cpp:284`, `VulkanLights.hpp:24-25`); handles change only on `Reserve` or ring growth (`VulkanGpuScene.cpp:286-301`). `VulkanFrameRenderer.cpp:699` records the readback every frame; it is read only with metrics (`:992-1010`). `VulkanGpuScene.cpp:633-645, 723-732` copies the object array to `m_Previous` every frame.
- **Why it matters:** CPU: about 5-25 us per frame for 117 writes (estimate at 50-200 ns each). GPU: about 0.03 ms at 50k static (derived: 12.8 MB at about 448 GB/s). Static Prepare in Hall is 0.02 ms (measured), so the absolute cost is small.
- **Fix:**
  1. `VulkanGpuScene.hpp/.cpp`: keep the nine handles last written per view per slot; write a set only when one differs.
  2. `VulkanGpuScene.cpp` and `VulkanFrameRenderer.cpp`: record the readback only when metrics are on.
  3. Optional, only if a 100k static capture shows Prepare above 0.05 ms: skip the previous-transform copy when no record was uploaded this frame or the last.
- **Effort:** S
- **Timing:** with V7's first GpuScene edit
- **Overlaps:** CQ-RND-08
- **Panel discussion:** re-rated medium to low by RFRAME after RRES confirmed the code and the static Hall measurement showed the cost is small.

#### CQ2-RFRAME-04 With every object moving, 6.4 MB of records are memcpy'd on the main thread and copied across PCIe each frame; V6's field reads 3.0-3.7 ms CPU preparation (p95) against a 3.5 ms budget, and the docs quote two budgets

- **Severity:** medium
- **Category:** slow (redundant copy) and slop (budget stated twice, differently)
- **Frequency:** per frame at 50k all moving; per entity per frame for placement
- **Rule:** 1 (budget text)
- **Sources:** RFRAME-4; RRES memory-type answer; CORE budget answer; CQ-RND-04
- **Evidence:**
  - `RenderWorld.cpp:259` (sync) and `:772-789` (`Place`) write each moving object's 128-byte record on workers (`RenderWorldState.hpp:43`); `VulkanGpuScene.cpp:404-407, 567-570` memcpys the whole array into the ring when at least half changed; `VulkanGpuScene.cpp:683-684` copies ring to device. `Upload` runs inside `DrawFrame` under the RecordSubmit frame section (`VulkanFrameRenderer.cpp:985, 1012`), so the memcpy is main-thread CPU preparation.
  - The ring is allocated at `VulkanFrameData.cpp:54-55` as `Mapping::Persistent`, which maps to `HostMapped` (`VulkanBuffer.cpp:33`) with `VMA_MEMORY_USAGE_UNKNOWN` and only HOST_VISIBLE|COHERENT required (`VulkanMemory.cpp:25-38`); VMA then picks the first zero-cost type (`vk_mem_alloc.h:14360-14385`), which on NVIDIA is system RAM (derived; the laptop's memory types were never logged). The GPU-copy cost is recorded: the GPU rose from 2.58 to 2.95 ms with every object moving, "each with 50k changed records copied" (`RenderingContentDesign.md:591`).
  - Budgets: FD-27's 3.5 ms (p95) (`RenderingContentDesign.md:433, 527, 591`; `DataModelDesign.md:526, 691`), section 9's "no regression against M7" (`VisualQualityDesign.md:224`). `VisualQualityDesign.md:508` says "inside its 5 ms budget": that number is the script's share-of-frames-under-5-ms statistic (`Benchmark-Windows3D.py:173`), not a budget.
- **Why it matters:** derived: the 6.4 MB host-to-device copy over PCIe 4.0 costs about 0.26-0.5 ms, most of Prepare's measured 0.63-0.65 ms. The main-thread memcpy is an estimated 0.3-0.6 ms; `record_submit_ns` was reported for the 10k-sprite scene (`RenderingContentDesign.md:385`: 0.47/0.52 ms) and the script computes it (`Benchmark-Windows3D.py:158, 269`), but it was never reported for the 50k all-moving case, and it also includes command recording and submission (`VulkanFrameRenderer.cpp:1027`). The 3.0-3.7 ms (p95) reading (`VisualQualityDesign.md:508`) is the "50k field, every object moving, 256 lights, 8 shadowed" case, not M7's no-light 50k benchmark (2.59-2.65 ms, `:294`), so the comparison is not like for like, and only its upper runs exceed 3.5 ms. The whole-array memcpy and PCIe copy already existed at M7 and FD-27 and are inside the 2.59-2.65 ms baseline, so they cannot explain V6's 0.3-0.9 ms increase, which stays unattributed.
- **Fix:**
  1. Docs only: state the budget once in `VisualQualityDesign.md` section 9 ("50k all moving, CPU preparation: at most 3.5 ms (p95), and no regression against M7 (2.59-2.65 ms)"); `:508` and `:343` point to it.
  2. Measure: split CPU preparation by stage for the V6 field against the same scene with lights off, so the V6 increase (light gather and upload, the extra depth-pass recording) is attributed; report `record_submit_ns` and preparation p50/p95 from a 50k all-moving capture; log the chosen VMA memory type per access once at startup (CQ2-RRES-10 step 1).
  3. If the memcpy matters: this is a new ring method (`VulkanUploadRing` has only `Push`, `VulkanFrameData.cpp:61-70`) plus a renderer seam change to give `VulkanGpuScene` job-system access, not a two-file snippet. Either split the whole-array push into 1,024-record `ParallelFor` chunks over a mapped span reserved from the ring, or, simpler and removing a copy, let the render-world sync workers (which already write each record once) write directly into the mapped ring.
  4. Later, as a design note: upload only the placement rows (`WorldRows`, 48 bytes, plus a 4-byte `Flags`) for placement-only objects and compute `NormalToWorld` in Scatter. At 50k all moving the code takes the whole-array path with no Scatter, so the note must add a placement-scatter path for that case. This changes the record contract, so it is not a snippet.
- **Effort:** M
- **Timing:** steps 1-2 now; step 3 before the V10 exit check
- **Overlaps:** CQ-RND-04, AA2-PERF-02, CQ2-RFRAME-12 (unattributed stretch)
- **Panel discussion:** CORE settled the budget question. RRES supplied the derived memory-type chain and corrected the ring citation. RFRAME confirmed the interpolation Restore pass does not run in the 50k scenes, so it is not part of this reading.
- **Verification:** confirmed with corrections; severity medium -> medium because it costs real time on the 50k all-moving goal path but blocks nothing. Corrected: budget citations, `record_submit_ns` was reported elsewhere, the V6 reading is a different scene from M7's, and the memcpy predates V6.

#### CQ2-RFRAME-05 `VulkanFrameRenderer::Pipelines` is a hand-copied mirror of eight members

- **Severity:** medium
- **Category:** readability (mirror copied by hand)
- **Frequency:** per swapchain recreation and per lit-shader reload; per pipeline added (V7, V8)
- **Rule:** 2
- **Sources:** RFRAME-5 (mirror part; the constructor-parameter part moved to CQ2-RRES-03)
- **Evidence:** `VulkanFrameRenderer.hpp:194-207` (struct: eight `shared_ptr`s plus `Smoothing`, `OutputFormat`, `DepthFormat`) mirrors `:345-347` (formats and `m_LitPipelines`), `:361` (`m_Sky`) and `:363-368`, plus the mode `m_AntiAliasing.Mode` (`:369`); `VulkanFrameRenderer.cpp:165-169` builds it member by member; `:287-300` checks eight fields and three equalities and assigns eight members; `:591-598` resets the eight pipelines one by one. The struct was last reshaped in `f5c5be4`, after the rules (rule 2 in new code).
- **Why it matters:** the resize path is sound today (`VulkanContext.cpp:864-872`), but each V7 and V8 pipeline must be added in the struct, the member list, `GetPipelines`, the reuse guard, the reuse assignment, `Destroy` and a `Replace*` function; a member missed in the reuse assignment is a null pipeline after the first resize.
- **Fix:**
  1. `VulkanFrameRenderer.hpp/.cpp`: replace the eight members with one `Pipelines m_Pipelines`; `GetPipelines` returns it; the constructor assigns `*reuse` whole when it matches, else builds; `Destroy` does `m_Pipelines = {}`; an `IsComplete()` member replaces the eight-way null check at `:287-289`. Say where the formats and mode live: either they move into `m_Pipelines` and every use of `m_OutputFormat` (8 uses) and `m_DepthFormat` (19 uses) is rewritten, or `Pipelines` splits into a pointer set held whole plus a separate format key, so no second copy remains. The `Replace*` functions and every reader of `m_Sky`, `m_Temporal`, `m_Smaa` and the others change to `m_Pipelines.X` (about 50 edited lines in two files, still one reviewable snippet).
- **Effort:** S
- **Timing:** with V7 (its first new pipeline)
- **Overlaps:** CQ2-RRES-03, CQ-VK-01
- **Panel discussion:** RFRAME narrowed the impact wording in round 2: no live null dereference, only the drift risk.
- **Verification:** confirmed with corrections; severity medium -> medium because V7 and V8 add pipelines through seven hand-kept places, though there is no live bug. Corrected: member and `Destroy` line ranges.

#### CQ2-RFRAME-06 Eight renderer functions run 100-135 lines and `VulkanContext.cpp` does seven jobs; V7, V8 and V10 edit several of them

- **Severity:** medium
- **Category:** readability (long functions, file with several jobs)
- **Frequency:** n/a (every V7/V8/V10 diff goes through them)
- **Rule:** 7
- **Sources:** RFRAME-6
- **Evidence:** `VulkanContext.cpp:924-1047` `DrawFrameWithView` (124 lines, incl. auto-exposure `:950-968` and a Halton lambda with jitter `:971-994`); `VulkanFrameRenderer.cpp:394-526` `BuildGraph` (133) and `:265-392` constructor (128); `VulkanGpuScene.cpp:381-515` `Plan` (135) and `:609-733` `RecordPrepare` (125); `RenderWorld.cpp:575-676` `BuildMaterial` (102; runs per material change, not per frame); `VulkanContext.cpp:627-735` `ApplyShaderReloads` (109); `VulkanRenderGraph.cpp:255-372` `Execute` (118). `VulkanContext.cpp` (1,304 lines) holds seven jobs: resource slots, swapchain lifecycle, a 190-line shader-interface table (`:416-605`, of which `CheckProgram` is `:512-605`, 94 lines), reload routing, material pipelines, the frame driver and the facade.
- **Why it matters:** at this length each step's diff mixes unrelated jobs and cannot be reviewed as a small snippet.
- **Fix (pure moves, in the step that next edits each; rule 7 forbids a separate polish pass):**
  1. With V7, `VulkanContext.cpp`: extract `AdaptExposure` and `NextTemporalView` from `DrawFrameWithView`, and `ReportShaderReloads` from its report loop (`:1037-1045`). This shortens `DrawFrameWithView`, not `ApplyShaderReloads`.
  2. With V7, `VulkanFrameRenderer.cpp`: `BuildGraph` becomes `AddPreparePasses`, `AddShadowPasses`, `AddScenePasses`, `AddOutputPasses(mode)`; constructor frame-set setup becomes `CreateFrameSlots()`.
  3. With the first step that edits `GpuScene::Plan` (whether V8's object-ID pass does is not established), `VulkanGpuScene.cpp`: `Plan` becomes `PlanMaterials`, `PlanLayout`, `PlanBlended`, `PlanTemplates`, `PlanObjects`; give the byte plan and the pushes one shared list (CQ-RND-11).
  4. With V7 (or whichever step next edits the shader tables): move the engine shader-interface functions and `CheckProgram` (`VulkanContext.cpp:416-605`) into `EngineShaderInterfaces.cpp/.hpp` (renamed from `LitShaderInterfaces`).
  5. `VulkanGpuScene::RecordPrepare`, `BuildMaterial`, `ApplyShaderReloads` and `RenderGraph::Execute`: no remaining M8 step is known to edit them, so they are left as they are until one does; then split in that step.
- **Effort:** M
- **Timing:** items 1, 2, 4 with V7; item 3 with the first step that edits `Plan`; item 5 on its trigger
- **Overlaps:** CQ2-X-02, CQ-X-05, CQ-RND-11
- **Verification:** confirmed with corrections; severity medium -> medium because the long functions gate every remaining M8 diff that touches them. Corrected: seven jobs, not six; `BuildMaterial` is not frame-path; item 1 does not shorten `ApplyShaderReloads`; item 4 timing; four functions had no item.

#### CQ2-RFRAME-07 The frame uniform is completed in two files with a dead cluster-mapping computation, and shadow-caster and material-pipeline choices are copied between passes

- **Severity:** low
- **Category:** slop (dead computation; duplicate helpers; stale comments)
- **Frequency:** per frame
- **Rule:** 1, 3
- **Sources:** RFRAME-9, RFX-4 step 3 (merged)
- **Evidence:** `VulkanDrawQueue.cpp:86-110` sets the cluster scale and bias (`:102, 105`, clamping `far >= near*2` at `:101`); `VulkanFrameRenderer.cpp:618-627` recomputes Clusters.X/Y with the same formula over the fitted light depths whenever any light is listed (clamping `far >= near*1.5` at `:623`). When no light is listed the shader returns before reading Clusters.xy (`Material.hlsli:506-508`) and the cluster pass is skipped (`VulkanFrameRenderer.cpp:423`), so the `VulkanDrawQueue.cpp` values never reach a consumer. `VulkanDrawQueue.hpp:67-68` ("The renderer fills in the shadow atlas's element and the debug view") and `VulkanFrameRenderer.cpp:603` name two completed fields when `Upload` completes six (Shadow, Debug, Environment, LocalLights, Clusters, LocalShadows, `:601-630`). `casterFor` is identical at `VulkanFrameRenderer.cpp:757-765` and `:791-799`; the material-pipeline guard is repeated at `:761, 795, 834, 859`. The slice formula is also inverted in `LightClusters.comp.hlsl:37-38` and `Material.hlsli:511`.
- **Why it matters:** the dead computation is misleading, not a second mapping the shader could disagree with: a reader editing the slice mapping in `VulkanDrawQueue.cpp` changes nothing. V8's decals or ID pass change caster rules, and the two `casterFor` copies have not drifted yet.
- **Fix:**
  1. `VulkanDrawQueue.cpp`: delete the dead scale/bias computation; leave Clusters.X and Y zero, keep the tile sizes (Z, W) and `ClusterProjection`. The single formula stays in `Upload`.
  2. `VulkanFrameRenderer.hpp/.cpp`: one `MaterialPipeline(table, shader)` helper and one `CasterFor(key)` member used by both shadow passes, the depth pass and the scene pass.
  3. `VulkanDrawQueue.hpp:67-68` and `VulkanFrameRenderer.cpp:603`: say "Upload completes the per-slot fields" (rule 3).
- **Effort:** S
- **Timing:** now (pure moves)
- **Overlaps:** CQ2-RLOOK-04
- **Verification:** confirmed with corrections; severity medium -> low because the first site's values are dead, so two mappings cannot reach the shader, and the lambda copies have not drifted. Corrected: the stale-comment citation (`VulkanDrawQueue.hpp:224-225` does not exist), the conditional overwrite, and the fix (delete, do not share).

#### CQ2-RFRAME-08 Frames in flight are declared in five classes, linked only by run-time range checks

- **Severity:** low
- **Category:** slop (duplicated capacity)
- **Frequency:** n/a (per change)
- **Rule:** 1, 6
- **Sources:** RFRAME-8 item 1, RFX-6, RLOOK CQ-RND-10 follow-up
- **Evidence:** `FrameSlots = 2` at `VulkanGpuScene.hpp:44` (`b17df69`, 2026-11-23), `VulkanRenderGraph.hpp:40`, `VulkanReadbackCompute.hpp:26`, `VulkanEnvironment.hpp:31` (`f5c5be4`) and `VulkanLights.hpp:39` (`adcce4f`), the last four after the rules were adopted. `VulkanFrameRenderer.hpp:391` sizes `m_Frames` from `VulkanRenderGraph::FrameSlots`, as do `m_LightCounts` (`:359`) and the arrays at `VulkanFrameRenderer.cpp:326, 346, 348`; `:1079` wraps `m_FrameIndex` modulo `m_Frames.size()` and passes it to the other classes. They check the index only through `.at()` (`VulkanGpuScene.cpp:519, 616, 757, 777, 788, 799, 828`; `VulkanEnvironment.cpp:274`; `VulkanLights.cpp:153-161, 189, 228-229, 289, 297`; `VulkanReadbackCompute.cpp:199-226`); `VulkanRenderGraph` uses explicit `slot >= FrameSlots` checks (`VulkanRenderGraph.cpp:259, 376`). No `static_assert` or shared constant ties them (grep). Precedent: `RendererDesign.md:79` already names `FramesInFlight` for the retirement rule, and CQ-RND-10 step 3 recommended this constant.
- **Why it matters:** a mismatch fails loudly (`std::out_of_range` on the first frame using the new slot), and no M8 step changes the count (V10's async compute is a second queue, `VisualQualityDesign.md:210`). It is a rule 1 regression in post-rule code, worth fixing now because V7 (GTAO history) is likely to add a sixth per-slot class.
- **Fix:**
  1. `VulkanFrameTimeline.hpp` (it owns retirement): `inline constexpr std::size_t FramesInFlight = 2;` with a one-line reason.
  2. Each class's `FrameSlots` becomes `= FramesInFlight` (each includes `VulkanFrameTimeline.hpp`), one or two headers per snippet. No `static_assert` is needed once one constant exists.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-RND-10 step 3, CQ2-RRES-02 (helpers moved there)
- **Verification:** confirmed with corrections; severity medium -> low because a mismatch fails loudly through `.at()` and no scheduled step changes the count. Corrected: four of five constants (not two) came after the rules; more sizing sites; the graph uses range checks, not `.at()`.

#### CQ2-RFRAME-09 Leftovers: dead CPU-visibility helpers, a push-constant-era plane limit with a check that cannot trigger, and stale record comments

- **Severity:** low
- **Category:** slop (dead code, check that cannot trigger, stale comments)
- **Frequency:** n/a
- **Rule:** 1, 3, 6
- **Sources:** RFRAME-10, VKR-7 step 1 (merged); CQ-RND-02, CQ-RND-09, CQ-RND-12 step 3
- **Evidence:**
  - `Visibility.hpp:11-33` `TransformBounds` and `:68-82` `ViewFrustum::Intersects`: `git grep -n "TransformBounds\|\.Intersects(" -- ':!ThirdParty' ':!docs'` finds only the definitions (RavenEngine, Games, Tests, scripts, cmake).
  - `VulkanGpuScene.hpp:63` `MaxCullPlanes = 16` and the throw at `VulkanGpuScene.cpp:710-711`: the cull shader loops `PlaneCount` with no bound (`Cull.comp.hlsl:42-44`); every producer is bounded at compile time (12 cascade planes, `ShadowCascades.cpp:54-82`; camera `std::array<Vec4, 6>`, `VulkanFrameRenderer.cpp:662`; local shadows `std::array<Vec4, 6>`, `VulkanLights.hpp:47`, 6 for cube and 5 for spot, `VulkanLights.cpp:262-281`). RRES verified it cannot trigger.
  - Stale: `RenderWorldState.hpp:37, 53, 57` (finished B3/B4 steps; bit 1 missing), `GpuScene.hlsli:24-25` (bit 0 twice), `RenderWorld.cpp:473` (orphaned comment), `VulkanGpuScene.hpp:206`, `VulkanContext.cpp:944`, `VulkanFrameRenderer.cpp:334-335`; `Cull.comp.hlsl:31` tests literal bits 1u/4u/8u.
- **Fix:**
  1. `Visibility.hpp`: delete `TransformBounds` and `Intersects`.
  2. `VulkanGpuScene.hpp/.cpp`, `VulkanFrameRenderer.cpp`: delete `MaxCullPlanes` and the throw; add `static_assert`s that each producer array fits the reservation at `VulkanFrameRenderer.cpp:639-640`; name the camera's 6 (`ViewFrustum::PlaneCount`).
  3. Comment snippets, two or three files each; name the hidden and shadow bits in `GpuScene.hlsli` and use them in `Cull.comp.hlsl`.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-RND-02, CQ-RND-09, CQ2-X-03

#### CQ2-RFRAME-10 `VulkanReadbackCompute` never clears its "recorded" flag, so exposure returns a stale measurement after frames that skipped the pass

- **Severity:** low
- **Category:** slop (stale comment over a stale read)
- **Frequency:** per frame while automatic exposure is off; per auto-exposure toggle
- **Rule:** 3
- **Sources:** RFRAME-11; verified by RLOOK
- **Evidence:** `VulkanReadbackCompute.cpp:219` is the only write of `m_Recorded` (declared at `VulkanReadbackCompute.hpp:74-75`); `Read` (`:222-227`) returns mapped words whenever it is true. `VulkanReadbackCompute.hpp:50-51` ("its words, or empty when it recorded no reduction") and `VulkanDepthRange.hpp:43-45` ("or nothing when it drew no depth or recorded no reduction") promise otherwise. `VulkanFrameRenderer.cpp:466-470` skips Exposure when auto exposure is off, while `:990-991` reads it every frame; `VulkanContext.cpp:955-958` seeds the adaptation from that stale value when auto exposure is switched on.
- **Why it matters:** a designer toggling automatic exposure sees the first adapted frames start from an old scene's luminance (a brief jump).
- **Fix:**
  1. `VulkanReadbackCompute.hpp/.cpp`: replace `Read` with a consuming `Take(slot)` that clears the flag.
  2. `VulkanExposure` and `VulkanDepthRange` call `Take`. Depth range keeps its keep-last behavior, because its caller assigns only when a value is present (`VulkanFrameRenderer.cpp:986-989`).
- **Effort:** S
- **Timing:** now
- **Overlaps:** none

#### CQ2-RFRAME-11 `RenderWorldSync::Rebuild` resets about 30 state fields by hand next to `Clear`'s `state = State{}`

- **Severity:** low
- **Category:** readability (mirror reset by hand)
- **Frequency:** per rebuild (scene change, journal resync)
- **Rule:** 2
- **Sources:** RFRAME-12
- **Evidence:** `RenderWorld.cpp:60-92` vs `:946-954`; `RenderWorldState.hpp:194-297` (about 35 members).
- **Fix:**
  1. `RenderWorldState.hpp`: group the members kept across a rebuild into `Binding` and the rest into `Content`.
  2. `RenderWorld.cpp`: `Rebuild` assigns `state.Content = {}` and a new generation. Check with the existing bit-identity probe.
- **Effort:** S
- **Timing:** with the next RenderWorld change (V8)
- **Overlaps:** none

#### CQ2-RFRAME-12 Per-frame allocations in the frame path, and a frame-thread stretch outside every trace column

- **Severity:** low
- **Category:** slow (hot-path allocation, unattributed work)
- **Frequency:** per frame; per 1,024-entity run per frame
- **Rule:** 8
- **Sources:** RFRAME-13 (cross-referenced with CQ2-DATA-01 step 3, same idiom)
- **Evidence:** `RenderWorld.cpp:225-229, 291` (FollowUp vectors; derived about 880 allocations per frame at 50k all moving); `VulkanContext.cpp:805-810, 857-861` (three vectors per frame in `UpdateMaterialPipelines`, called at `:1015`); `VulkanRenderGraph.cpp:305, 380`; `VulkanFrameRenderer.hpp:298`; `VulkanContext.cpp:1014-1017` (`preparation.End()` before `UpdateMaterialPipelines` and `m_Uploads.Submit()`).
- **Why it matters:** small each (estimate well under 0.1 ms per frame together), but none is in the AA2-PERF-09 inventory. The stretch after `preparation.End()` is counted in CPU preparation (work minus waits, `Benchmark-Windows3D.py:165-166`) but in no stage column, so it is unattributed, which hides part of the V6 CPU increase (CQ2-RFRAME-04).
- **Fix:**
  1. `VulkanContext.cpp`: wrap `UpdateMaterialPipelines` and `Submit` in their own frame section, or move `preparation.End()` after them.
  2. `VulkanRenderGraph.cpp`: member scratch vectors for attachment infos and ticks.
  3. `VulkanContext.cpp`: publish material pipelines only when one was rebuilt (a dirty flag).
  4. `RenderWorldState.hpp`, `RenderWorld.cpp`: keep FollowUps as member scratch (clear, keep capacity); same idiom as CQ2-DATA-01 step 3 (CQ2-X-07).
- **Effort:** S
- **Timing:** steps 1-2 now; 3-4 with the next edit of their file
- **Overlaps:** CQ2-X-07, AA2-PERF-09

### 7.2 RLOOK: shading, lighting and post-processing

#### CQ2-RLOOK-01 Debug and collider lines are pushed away from the camera since V1's reverse-Z: the depth nudge and its comment still assume forward-Z

- **Severity:** high
- **Category:** correctness (a stale reader of the depth convention, behind a stale comment)
- **Frequency:** n/a as a cost (a correctness defect); visible on every debug-line draw (F10 collider view, game debug draws)
- **Rule:** 3
- **Sources:** RFX-1; verified by GP by arithmetic
- **Evidence:** `DebugLine.vert.hlsl:25-27` ("pull them toward the camera"; `output.Position.z -= 0.0002 * output.Position.w`; the nudge dates from `aa0cc37`, forward-Z era, and the shader last changed in `3a8bc83`); `VulkanDebugLinePipeline.cpp:71-76` sets the depth state (`depthTestEnable` `:73`, `depthWriteEnable` `:74`, reverse-Z comment `:75`, GREATER_OR_EQUAL `:76`) and its comment at `:70` ("Lines on a surface pass the depth test") is false today; `CameraView.hpp:166-185` (perspective, z terms at `:182-184`) and `:139-164` (orthographic) are reverse-Z with a finite far plane. `VisualQualityDesign.md:261` records that V1 flipped the debug-line compare op; the shader line was the one reader of the convention that was missed. `depthClampEnable` is false, so a line whose clip z goes below 0 is clipped.
- **Why it matters:** in reverse-Z, subtracting from z moves every line away from the camera, so any line lying on its own visible face fails the depth test against the scene, whatever the push size; only silhouette edges with farther geometry behind them stay visible. Derived by GP: in the Physics sample (default lens n = 0.1, f = 100, `SamplesTool.cpp:391`, `CameraComponent.hpp:50-51`) the crates are about 15 m away and their outlines are pushed about 0.46 m back. Lines beyond `n*f/(n + 0.0002*(f-n))` are clipped: beyond 83 m with the default lens (the last 17% of its 100 m range), 273 m with the Samples 600 m lens, 345 m in Overlook (n = 0.5, f = 400, `SamplesTool.cpp:491-492`). The FD-32 iteration view shows almost nothing it exists to show. (Derived: `out/captures` has no F10 capture, so when anyone last looked cannot be checked.)
- **Fix:**
  1. `DebugLine.vert.hlsl`: replace the subtraction with a named relative nudge `output.Position.z *= 1.0 + RavenDebugLineDepthNudge` with k = 2.5e-4, and a comment stating reverse-Z and why that value: in perspective the pull is about `k*d*(f-d)/f` (millimetres at 15 m); with an orthographic camera it is `k*(f-d)` metres, so k = 1e-3 would pull lines near an f = 100 camera by up to 0.1 m. The far plane stays at 0, and only lines within `ndc > 1/(1+k)` of the near plane are newly clipped. Fix the `VulkanDebugLinePipeline.cpp:70` comment in the same snippet.
  2. Hand check in Debug: F10 in the Physics sample shows outlines on their visible faces.
  3. After CQ2-GP-09 lands: the same check after Shift+F8.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-GP-09, CQ2-GP-05
- **Panel discussion:** GP corrected the original "500 m" cutoff (it assumed an infinite far plane) and confirmed the rest.
- **Verification:** confirmed with corrections; severity high -> high because a live defect in the FD-32 iteration tool comes from a stale convention reader, though it costs no frame time. Corrected: pipeline comment and projection line numbers, frequency and category, the beside-the-point crate-size comparison, the clip-distance wording; step 1 now picks one k, and the restart check is split out so it does not block on CQ2-GP-09.

#### CQ2-RLOOK-02 BRDF and sky-sampling math is written twice; only comments tie the shading include to the environment passes

- **Severity:** medium
- **Category:** slop (duplicate math)
- **Frequency:** n/a (correctness coupling between per-pixel shading and the map build)
- **Rule:** 1
- **Sources:** RFX-2
- **Evidence:** `Material.hlsli:256-261` = `Environment.hlsli:161-166` (GGX; the prefilter pdf in `EnvironmentSpecular.frag.hlsl:29`); `Material.hlsli:264-270` = `BrdfLut.frag.hlsl:14-20` (Smith visibility; `BrdfLut.frag.hlsl:3` says it must match `RavenShade`, so a comment is the only tie); Schlick term `pow(1 - voh, 5)` at `BrdfLut.frag.hlsl:42` duplicates `RavenFresnel` at `Material.hlsli:274`; roughness floor 0.045 at `Material.hlsli:622` and `BrdfLut.frag.hlsl:26`; equirect mapping at `Material.hlsli:290-300` and `Environment.hlsli:12-16, 27-37`; pi twice (`RavenPi`, `Material.hlsli:235`; `EnvironmentPi`, `Environment.hlsli:8`); the importance-sampling tangent frame at `Environment.hlsli:155-157` and `EnvironmentIrradiance.frag.hlsl:12-14`; cut-out alpha rule at `Shadow.frag.hlsl:17-19` and `Material.hlsli:205-207, 229-233`. Energy compensation (`Material.hlsli:631`) depends on the LUT matching `RavenVisibility`.
- **Why it matters:** a change to one side mis-scales every reflection or misaligns reflections from the visible sky, and the interface checker cannot see HLSL-to-HLSL drift. No bug from it yet, and V7 and V8 plan no BRDF edits.
- **Fix:**
  1. New `Shaders/Raven/Brdf.hlsli` (pi, `RavenMinRoughness` with its reason, distribution, visibility, Fresnel); `Material.hlsli` includes it. Everything moved there carries the `Raven` prefix, because the public `Material.hlsli` puts it in every game material shader's namespace; the prefilter-only helpers (`Hammersley`, `ImportanceSampleGgx`, the tangent frame) stay in `Environment.hlsli`.
  2. `Environment.hlsli` and `BrdfLut.frag.hlsl` include it and drop their copies. Keep `EnvironmentPi` as an alias of `RavenPi` (it is used about ten times across `Environment.hlsli`, `EnvironmentIrradiance.frag.hlsl` and `EnvironmentSpecular.frag.hlsl`) or rename every use in the same snippet, or the step does not compile.
  3. New `Shaders/Raven/Equirect.hlsli`; `RavenSampleSky` and `SampleEquirect` use it.
  4. A small alpha-only `RavenMaterialAlpha(input)` used by `RavenGetSurface` and `Shadow.frag.hlsl`; it must not route the shadow pass through `RavenGetSurface`, which samples the normal, ORM and emissive maps.
  Validate each with a capture compare (expect identical pixels); public names stay.
- **Effort:** S
- **Timing:** now (it moves functions but changes no fixture line; RLOOK's challenge accepted)
- **Overlaps:** CQ-RND-10, CQ2-RLOOK-08
- **Verification:** confirmed with corrections; severity medium -> medium because it is a rule 1 violation in post-rule code with a real silent-drift risk, but no bug yet. Corrected: equirect and tangent-frame sites, an added Schlick copy, the cut-out lines; the fix keeps unprefixed helpers out of the public include and handles `EnvironmentPi`.

#### CQ2-RLOOK-03 The depth prepass runs the full lit vertex program to write depth only (2.34-2.47 ms on the 50k field); whether a leaner program would save anything is unmeasured

- **Severity:** low
- **Category:** slow (GPU vertex work, unproven) and correctness hardening (invariant position)
- **Frequency:** per vertex per frame, in addition to the same program in the scene pass
- **Rule:** none
- **Sources:** RFX-3
- **Evidence:** `VulkanFrameRenderer.cpp:118-121` builds the Depth pipeline from the lit `Color.vert` with all five attributes and no fragment stage (deliberate: the comment at `:118`, the `precise` block at `Color.vert.hlsl:93-95`, `VisualQualityDesign.md:495`); `Color.vert.hlsl:53-121` reads object, material and previous records and writes 8 user varyings plus `SV_Position` (`:37-48`) while the prepass uses only the position. Both programs read the same single interleaved binding with stride `sizeof(ColorVertex)` (`VulkanColorPipeline.cpp:52-57`), so attribute fetch would not change with a position-only program. Recorded: depth 2.34-2.47 ms on the field (`VisualQualityDesign.md:500-504`); the field's vertex cost is deferred to mesh detail levels after M8 (`:507`), and the field runs at 107-110 FPS against the 60 FPS floor. The shadow pass (0.67-0.69 ms in the V3 record, `:370`; about 0.7 or 1.0 ms in later records, `:437`) draws a caster-culled set into shadow tiles, so it is not the same workload.
- **Why it matters:** with no fragment stage, all eight varyings are dead at pipeline link and drivers routinely strip the reads and math that feed them, so a position-only program may remove little. The earlier "1-1.7 ms" saving is an unsupported estimate, not derived arithmetic. What stands is the exactness point: the prepass and scene pass share one SPIR-V binary with `precise` (18 NoContraction decorations, 0 Invariant in the x64-debug `Color.vert.spv`, not re-verified because spirv-dis could not be run), so any future separate program needs the SPIR-V `Invariant` decoration on the position output of both programs, or EQUAL depth testing produces speckles.
- **Fix:**
  1. Independently and first: add Invariant to `Color.vert`'s position if DXC can emit it (`[[vk::ext_decorate(18)]]`, confirmed with spirv-dis), so the existing contract holds on any driver.
  2. Profile the Depth pass with an Nsight GPU trace (vertex ALU and record reads vs raster or attribute fetch). If the pass is raster- or fetch-bound, close the finding: a position-only program cannot help, because the vertex stream stays interleaved.
  3. Only if step 2 shows ALU or record-read time: an ignored probe with a position-only program sharing one `precise` clip function (CQ2-RLOOK-10 step 2) and Invariant on the position in both programs.
  4. Only if it saves 0.3 ms or more: register the program in `ShaderLibrary` and `CheckProgram` and use it at `VulkanFrameRenderer.cpp:118-121`. Record numbers in `VisualQualityDesign.md`.
  This is a measurement only; it does not reopen the owner-visible deferral of field vertex cost to mesh LODs after M8.
- **Effort:** S (steps 1-2); M if steps 3-4 are taken
- **Timing:** step 1 now; step 2 before V10's exit measurements
- **Overlaps:** CQ2-RLOOK-15
- **Verification:** overstated; severity medium -> low because the claimed saving is unsupported (dead varyings are stripped at link, attribute fetch is shared, the shadow comparison is not like for like) and the field is far above the floor. Corrected: varying count, the shadow figure's source, the evidence of deliberate design; the fix now leads with Invariant and the trace, with the program conditional.

#### CQ2-RLOOK-04 Light-cluster, shadow-tile and histogram limits are written in C++ and HLSL with no tie between them

- **Severity:** medium
- **Category:** slop (C++/HLSL duplicate table)
- **Frequency:** n/a (silent mis-shading on the first edit; V8 decals and V10 settings edit these)
- **Rule:** 1, 6
- **Sources:** RFX-4 (step 3 merged into CQ2-RFRAME-07); BLD answer on globs
- **Evidence:** `VulkanFrameData.hpp:71-83` vs `Frame.hlsli:80-87` (tiles 16 and 9, slices 24, max lights 64, tile 512); `VulkanLights.hpp:24-25` guards `FirstLocalShadowView` with a literal `== 5` while the shader uses `RAVEN_FIRST_LOCAL_SHADOW_VIEW 5u`; `VulkanExposure.hpp:17-20` vs `ExposureHistogram.comp.hlsl:19-21` (bin count, log range); sampling stride 64 at `VulkanExposure.cpp:10, 14` vs `* 4u` in the shader (`:31`). The cluster constants are also consumed at `LightClusters.comp.hlsl:12, 28-30, 50, 53`, `Material.hlsli:494-496, 511-515`, `VulkanDrawQueue.cpp:106`, `VulkanLights.cpp:82`, `VulkanFrameRenderer.cpp:414, 629-630, 807-811`. `ShaderLibrary.cpp:280-284` passes no `-D` defines, and the interface check compares buffer layouts, not constants. Not duplicated: `LocalShadowTilesPerRow` reaches the shader at run time (`VulkanFrameRenderer.cpp:629`, `Material.hlsli:493`); the exposure workgroup size is already checked (`VulkanExposure.cpp:21`).
- **Why it matters:** a mismatch is never rejected: lights land in wrong tiles or the meter's EV shifts, with no error. V8 puts decals into the clustered lists, so an edit within M8 is plausible.
- **Fix:**
  1. New `Shaders/Raven/Limits.hlsli` of plain `#define`s that DXC and MSVC both parse (plain integers or unsuffixed floats; `5u` is fine, the float `512.0` at `Frame.hlsli:85` becomes the integer 512 with the shader casting); include a macro for the histogram's sampling stride (4). `Frame.hlsli` and `ExposureHistogram.comp.hlsl` include it. Because it is `.hlsli`, the existing glob (`cmake/RavenContent.cmake:24`) already rebuilds shaders when it changes. It sits under `Raven/` and is visible to game shaders, so keep `RAVEN_`-prefixed names and say they are engine limits, not a contract for games.
  2. `VulkanFrameData.hpp`, `VulkanExposure.hpp`: include it by its path under `Private/` (`Renderer/Shaders/Raven/Limits.hlsli`) and define their constexprs from the macros (`VulkanExposure.cpp:14` derives 64 as 16 times the stride); `VulkanLights.hpp`'s assert compares with the macro.
- **Effort:** S
- **Timing:** now (before V8 adds decals)
- **Overlaps:** CQ-RND-10, CQ2-BLD-10
- **Panel discussion:** BLD pointed out that a `.h` file would not trigger shader rebuilds without a glob change. RLOOK's `.hlsli` name removes the dependency; the lead takes it.
- **Verification:** confirmed with corrections; severity medium -> medium because a mismatch is silent and V8 plausibly edits these. Corrected: more consumer sites, the float tile literal, two values that are not duplicated; the fix adds the stride macro and the include path.

#### CQ2-RLOOK-05 Public enums (`LocalLightShape`, `CameraToneMapper`) are re-encoded as bare integers and tested as magic numbers in C++ and HLSL

- **Severity:** low
- **Category:** slop (duplicate encoding)
- **Frequency:** n/a (per pixel per light at run time; cost is correctness on the next shape or curve)
- **Rule:** 1, 10
- **Sources:** RFX-5
- **Evidence:** `LocalLightComponent.hpp:9-20`; `SceneLighting.hpp:37-38` stores `uint32_t Shape`; `GameSession.cpp:593` validates `> 3`; `VulkanLights.cpp:205, 236, 241, 270`; `Material.hlsli:473` (`<= 1u` cube test), `:532, 575, 589` (shape tests); `ToneMap.frag.hlsl:12, 125-130`; `VulkanFrameRenderer.cpp:539`; `SceneLighting.hpp:24` (tone-mapper comment mirror) and `:97` (`Look.ToneMapper > 2`, a second magic bound); `Material.hlsli:612` tests the lit flag bit as `(Flags & 1u)` although C++ names it `GpuMaterialLit` (`RenderWorldState.hpp:76`, with `GpuMaterialCutout` at `:78`); `GpuScene.hlsli:24-25` repeats "// Bit 0: lit." (`Material.hlsli:652` tests the debug view, not a flag bit).
- **Why it matters:** the enums are pinned and append-only, so existing values cannot move, and the V6 record excludes tube, disc and spot-pattern lights from M8 (`VisualQualityDesign.md:441`); no M8 step adds a tone curve. The next shape or curve edit is beyond M8, and the `<= 1u` cube-face test is the easiest compare to miss then.
- **Fix:**
  1. `Limits.hlsli` (with CQ2-RLOOK-04): `RAVEN_LIGHT_POINT` ... `RAVEN_LIGHT_RECT` with "pinned to ECS::LocalLightShape"; use in `Material.hlsli`.
  2. `VulkanLights.cpp`: `static_assert` each against the enum; named comparisons.
  3. `ToneMap.frag.hlsl`: named curves, asserted where filled (`VulkanFrameRenderer.cpp:539`).
  4. `GpuScene.hlsli`: HLSL bits named after the existing C++ constants (`GpuMaterialLit`, `GpuMaterialCutout`), `static_assert`ed against `Limits.hlsli`; delete the duplicated comment line at `GpuScene.hlsli:24`.
  5. Next contract batch: `SceneLighting.hpp` stores the typed enums; `GameSession.cpp` validates against the enum's last value, and `SceneLighting.hpp:97`'s `> 2` goes too.
- **Effort:** S
- **Timing:** steps 1-4 as polish riding CQ2-RLOOK-04's `Limits.hlsli`; step 5 in the next contract batch
- **Overlaps:** CQ2-RLOOK-18, CQ2-RLOOK-04
- **Verification:** confirmed with corrections; severity medium -> low because the enums are pinned and append-only and the next shape or curve is beyond M8. Corrected: `:652` is a debug-view test; added sites; the shapes are excluded from M8, not named for it.

#### CQ2-RLOOK-06 `VulkanEnvironment`'s rebuild key mirrors its inputs as a hand-copied `float[10]` read back by index

- **Severity:** low
- **Category:** readability (hidden ordering; mirror copied by hand)
- **Frequency:** per frame while `queue.Environment` is set (`VulkanFrameRenderer.cpp:428-433`), at a negligible ten float compares; the finding is about drift risk, not cost
- **Rule:** 2
- **Sources:** RFX-7
- **Evidence:** `VulkanEnvironment.hpp:35-49` (`Inputs`: Photo, PhotoScale, RotationCos/Sin, Sun, SunIlluminance, SunColor), `:95-101` (`Key` with `std::array<float, 10> Values`); `VulkanEnvironment.cpp:294-295` copies ten floats in an unnamed order; `:358` reads `Values[0]` as the photo scale. `Inputs` is filled at `VulkanDrawQueue.cpp:111-128`; `VulkanFrameRenderer.cpp` passes it through (`:432`) and reads fields in the sky pass (`:910-917`). Written in `f5c5be4` (V4), after the rules. Today the copy is complete.
- **Why it matters:** a new sky input added to `Inputs` but not to the list never triggers a rebuild (stale sky maps, visible and quickly noticed); a reorder changes what `Values[0]` means. No remaining step is known to add an environment input.
- **Fix (smallest, `VulkanEnvironment.hpp/.cpp` only):**
  1. Store `Inputs` whole in `Slot` as `Built` (it already holds the `std::shared_ptr<const SkyImage>` that `m_PhotoSource` keeps alive), compare it with one local function in `VulkanEnvironment.cpp`, and read `Built.PhotoScale`. A defaulted `operator==` does not compile today: `Vec3` (`Public/Raven/Math/Transform.hpp:11-15`) has no `operator==`, and adding one to that public, contract-hashed header would ride the rule 10 batch.
- **Effort:** S
- **Timing:** now (before V7; fog joins the key only if V7 bakes it into the maps)
- **Overlaps:** none
- **Verification:** confirmed with corrections; severity medium -> low because the copy is complete today and drift would show as visibly stale sky maps. Corrected: the filling function lives in `VulkanDrawQueue.cpp`; the proposed defaulted `operator==` would not compile, so the fix compares in one local function.

#### CQ2-RLOOK-07 `RavenLocalLights` (99 lines) and `VulkanLights::Upload` (128 lines) are likely edited by V8 and already contain duplicated internal copies; `ComputeShadowCascades` is 160 lines

- **Severity:** medium
- **Category:** readability (long functions)
- **Frequency:** per pixel per cluster light; per frame (a location, not a cost claim: DXC inlines and the duplicates are common-subexpression candidates)
- **Rule:** 7, 1
- **Sources:** RFX-8
- **Evidence:** `Material.hlsli:504-602` (rect branch inlined `:532-570`, range window recomputed with `pow(x, 2.0)` at `:542`, mathematically identical to `RavenLightFalloff`'s `ratio * ratio` at `:413-418`; `cross(light.Right.xyz, forward)` built three times, `:539, 556`; shadow distance recomputed at `:468` although the caller has `distanceSquared`); `VulkanLights.cpp:164-291` (the spot cone `{cos(outer), 1/max(cos(inner)-cos(outer), 1e-4)}` built twice, `:212-214` and `:284-285`; the second overwrites `Cone` to add the tile and texel scale, so a formula change in one place makes shadowed and unshadowed spots shade differently); `ShadowCascades.cpp:113-272`. The copies are duplicated, not yet drifted. V8 puts decals into the clustered lists (`VisualQualityDesign.md:187, 203`), so the cluster lookup at `:507-515` is very likely edited in V8.
- **Fix (in V8's series):**
  1. `Material.hlsli` (or `LocalLights.hlsli`, CQ2-RLOOK-08): extract `RavenClusterRange`, `RavenLightWindow` (shared with `RavenLightFalloff`), `RavenRectLight`, `RavenPunctualLight`; check with an image comparison of Hall before and after, within the 2/255 image rule.
  2. If V8's decal listing goes through `VulkanLights`: split `Upload` into `ListLights`, `WriteRecord` (the only place the cone is built) and `PlaceShadow` with cube and cone helpers.
  3. `ComputeShadowCascades`: split only if V10 edits it.
- **Effort:** M
- **Timing:** with V8
- **Overlaps:** CQ2-X-02
- **Verification:** confirmed with corrections; severity medium -> medium because rule 7 applies to the two functions V8 is very likely to edit. Corrected: "duplicated", not "drifted"; cone lines; whether V8 edits `Upload` is likely, not stated.

#### CQ2-RLOOK-08 `Material.hlsli` is both the game-facing material contract and the whole lighting engine in one 673-line file

- **Severity:** medium
- **Category:** readability (file with several jobs)
- **Frequency:** n/a (every lit and material shader includes it)
- **Rule:** none directly (the AGENTS.md "organize files by responsibility" guidance and the B0 shader contract; rule 10 only by analogy, since `Material.hlsli` is the shader-facing contract but not part of the game DLL's contract hash)
- **Sources:** RFX-9
- **Evidence:** `Material.hlsli` is 673 lines: `:1-253` contract (bindings, inputs, accessors, `RavenOutput`); `:255-655` engine internals (BRDF, sky sampling, sun and local shadow filters, cascade selection, rect irradiance, `RavenLocalLights`, `RavenShade`); `:657-671` `RavenApplyLighting` (contract again); `:1-9` tells game authors to write against "these declarations and functions"; included by `Games/Samples/Content/Shaders/Stripes.hlsl:3`, `Wave.hlsl:6` and eight engine shaders. Splitting keeps reload working: DXC's include list makes every include an input (`DevelopmentReload.md:23`), and `cmake/RavenContent.cmake:24` globs `*.hlsli`.
- **Why it matters:** reviewers cannot tell a contract change from an internal one, and V7 (AO and fog in `RavenShade`) and V8 (decals in the cluster loop) change the internals.
- **Fix (at the start of V7's series):**
  1. After CQ2-RLOOK-02: move shadow functions to `Shadows.hlsli` in the shader root beside `GpuScene.hlsli` and `Environment.hlsli` (also on the include path), not under `Raven/`, which holds only game-facing headers.
  2. Move falloff, specular, rect irradiance and `RavenLocalLights` to `LocalLights.hlsli` in the shader root.
  3. `Material.hlsli` includes both, keeps the contract and `RavenShade`; its header lists which functions are stable.
  Public names unchanged. `scripts/Test-Windows3DLive.py:231-232` edits `Raven/Material.hlsli` for the header-reload check; if its anchor text moves into a split file, the fixture edit rides in the same snippet.
- **Effort:** M
- **Timing:** with V7
- **Overlaps:** CQ2-RLOOK-02, -07, -16; CQ2-BLD-06 (fixture anchors must land first)
- **Verification:** confirmed with corrections; severity medium -> medium because V7 and V8 both edit the internals that game material shaders include. Corrected: `Wave.hlsl:6`; loose rule citations; internal headers go in the shader root, not `Raven/`.

#### CQ2-RLOOK-09 Shadow filter reach, normal offset, tile margin and caster margin are unnamed numbers in C++ and HLSL with no stated relationship

- **Severity:** medium
- **Category:** readability (unnamed tuning)
- **Frequency:** per pixel (shadow lookups); per frame (caster volumes)
- **Rule:** 6, 1
- **Sources:** RFX-10
- **Evidence:** `RavenShadowFilter` (`Material.hlsli:306-327`) receives `p - 0.5` (p = texel coordinate), takes `base = floor(p - 0.5)` and gathers at texel corners `base+1` and `base+3` (`:311-318`); by gather semantics those return texels base..base+3, so the footprint is asymmetric (about 1.5 texels before p and 3 after, weighted centre one texel past p), while the comment at `:302-305` says "from one before to two after the position" (rule 3; derived from gather semantics, unverified on screen). `:341` (cascade margin `2.0 * texel / share`, whose reason "Two texels of margin keep the filter inside the cascade's own square" is wrong for the code's footprint), `:382` and `:470` (`1.5 + 1.5 * grazing`, twice), `:496` (local-tile clamp `1.5 .. RAVEN_LOCAL_SHADOW_TILE - 3.0`, whose upper bound matches the code's actual footprint and whose lower bound is one texel looser than needed); `VulkanLights.cpp:26` (`ShadowTileMargin` is named with a reason; only the `4.0f` texels inside it are unnamed); `ShadowCascades.cpp:268` (caster margin `4.0f * texel`, applied as `plane.W + margin` at `:84`).
- **Why it matters:** these are one design: offset plus reach must fit inside the margins. Derived: at p = N-2 the footprint reaches texel N with weight 0.5, one texel into the neighbouring cascade square, and the forward reach is up to about 3 texels plus the 3-texel normal offset against the 4-texel caster margin; the likely visible effect is a one-texel shadow shift, partly masked by the normal offset (unverified on screen). V10 makes the filter a quality setting (`VisualQualityDesign.md:496`), which moves all of them at once.
- **Fix:**
  0. Settle the filter footprint first: either gather at `base` and `base+2` so the tent centres on p, or correct the comment to the code's footprint; check with a Hall or field capture against the 2/255 image rule. Naming a reach before this would encode a number the code does not have.
  1. After CQ2-RLOOK-04 creates `Limits.hlsli`: named reach, offset range and margin, each with its reason and the inequality they must satisfy.
  2. One `RavenShadowNormalOffset(grazing)` used by sun and local shadows; if CQ2-RLOOK-08 step 1 lands first, put it in its final file (`Shadows.hlsli`).
  3. `VulkanLights.cpp`, `ShadowCascades.cpp`: use the names; name the remaining literals.
  4. With V10: derive margins from the selected filter's reach.
- **Effort:** S
- **Timing:** steps 0-3 now; step 4 with V10
- **Overlaps:** CQ2-RLOOK-04, CQ2-RLOOK-08
- **Verification:** confirmed with corrections; severity medium -> medium because V10 moves these values together and the filter comment contradicts the code. Corrected: the filter's actual footprint (asymmetric, centred one texel past p); `ShadowCascades.cpp:175, 194, 225` dropped (unrelated, already explained); `VulkanLights.cpp:26` is already named; a step 0 settles the footprint before naming.

#### CQ2-RLOOK-10 Small shader helpers are copied across programs: the camera-motion sentinel, luminance weights, sRGB decode, view-clip selection and bindings

- **Severity:** low
- **Category:** slop (duplicates)
- **Frequency:** n/a
- **Rule:** 1
- **Sources:** RFX-11; CQ-RND-10 step 1
- **Evidence:** sentinel named at `Material.hlsli:56`, literal at `Sky.frag.hlsl:47`, `Sprite.frag.hlsl:31`, `DebugLine.frag.hlsl:13`, read as `> 60000.0` in `Temporal.frag.hlsl:127`; Rec.709 luminance in four places and Rec.601 in `Wireframe.frag.hlsl:7`; `DecodeSrgb` in `ToneMap.frag.hlsl:32-37` and `SmaaBlend.frag.hlsl:5-10`; view-clip selection in `Color.vert.hlsl:96-111` and `Shadow.vert.hlsl:39-51`; the `QuadOutput` interface struct hand-copied in `Overlay.vert.hlsl:82-94` and `Overlay.frag.hlsl:9-20` (completeness critic); bindings redeclared in `Shadow.vert.hlsl:8-9`, `ExposureHistogram.comp.hlsl:5`; C++ `Pi` at `VulkanLights.cpp:21`.
- **Fix:**
  1. `Raven/Common.hlsli`: luminance, camera-motion sentinel plus `RavenIsCameraMotion`, sRGB encode/decode, column transform. Use it in at most three shaders per snippet.
  2. `Raven/View.hlsli`: `RavenViewConstants` and a `precise` `RavenViewClip`, used by `Color.vert`, `Shadow.vert` (and CQ2-RLOOK-03's program).
  3. `VulkanLights.cpp`: `std::numbers::pi_v<float>`.
- **Effort:** S
- **Timing:** steps 1 and 3 now; step 2 with V8 (its ID pass adds a third vertex program)
- **Overlaps:** CQ-RND-10, CQ2-RLOOK-02

#### CQ2-RLOOK-11 Environment push-constant offsets are literal numbers in another file, matching the shader rather than the C++ struct

- **Severity:** low
- **Category:** slop (layout fact written twice)
- **Frequency:** per shader reload; per constant added
- **Rule:** 1
- **Sources:** RFRAME-7 item 1, RFX-12 item 1, VKR-3 step 3 (merged)
- **Evidence:** `VulkanContext.cpp:570, 573` check `{0, 16, 32, 48, 64}` and `{0, 8, 12}`; the structs are file-local in `VulkanEnvironment.cpp:30-46`; `TableConstants` has separate `Width`/`Height` floats (`:42-43`) while `BrdfLut.frag.hlsl:6-11` declares `float2 Size`, so the literal's three entries match the shader, not the C++ struct's four; `EnvironmentPass.hlsli:8-21` declares the five `float4`s in the C++ order, so the literals are correct today. Inside the same switch, the sky case (`VulkanContext.cpp:576-583`) uses `offsetof` through the same `EnvironmentFragmentInterface` helper (`:463-472`), as do tone map, temporal, SMAA, depth range, exposure and lights. `CheckProgram` runs only on shader reload (handed to `ShaderLibrary::Watch` at `VulkanContext.cpp:1245`, `ShaderLibrary.cpp:347-358`), not at startup.
- **Why it matters:** `CheckShaderInterface` compares the whole offset list (`ShaderInterface.cpp:444-446`), so a shader-side change is rejected. What goes undetected is an edit to the C++ structs only (a reorder or inserted field in `VulkanEnvironment.cpp:30-46`) with the literals left alone: the shader then reads misplaced push constants with no error. A latent, developer-only drift on passes rebuilt only when the sky changes.
- **Fix:**
  1. `VulkanEnvironment.hpp/.cpp`: move the constants structs to the header (`TableConstants` with `float Size[2]` or `std::array<float, 2>` matching the shader; Raven has no public `Vec2`) and add `static GetInterfaces()` built with `offsetof`, following `VulkanExposure::GetInterface`.
  2. `VulkanContext.cpp:567-574` calls it.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-RRES-05
- **Verification:** confirmed with corrections; severity medium -> low because a shader-side drift is already rejected and the remaining C++-only drift is latent and developer-only. Corrected: what the reload check catches and when it runs; no `Vec2` type exists.

#### CQ2-RLOOK-12 Full-screen and cascade plumbing: a one-user wrapper, a written-only member and stale comments

- **Severity:** low
- **Category:** slop (wrapper, dead member, stale comments)
- **Frequency:** n/a
- **Rule:** 3
- **Sources:** RFX-12 items 2-4
- **Evidence:** `VulkanToneMapPipeline.hpp:15-46` adds only a typed `Record`; its comment `:11-14` describes two push constants (seven fields since V5); `VulkanContext.cpp:431`; `VulkanFullscreenPipeline.hpp:11-13` lists 2 of 10 users; `ShadowCascades.hpp:58-60` `ClampsDepth` (declared at `:60`), written only at `ShadowCascades.cpp:117`, read nowhere (grep over RavenEngine, Games, Tests, docs).
- **Fix:**
  1. `VulkanFullscreenPipeline::Record` becomes a template on the constants type with a size assert; move the tone-map constants beside the others in `VulkanFrameRenderer.hpp`; delete `VulkanToneMapPipeline.hpp` (lands with CQ2-RRES-03 step 2).
  2. Fix the two comments.
  3. Delete `ClampsDepth`.
- **Effort:** S
- **Timing:** steps 2-3 now; step 1 with CQ2-RRES-03
- **Overlaps:** CQ2-RRES-03

#### CQ2-RLOOK-13 The light-cluster pass re-transforms every light in every cluster and compacts lists with an unnecessary global atomic

- **Severity:** low
- **Category:** slow (redundant GPU work)
- **Frequency:** per frame, per cluster (3,456) x per listed light
- **Rule:** none
- **Sources:** RFX-13
- **Evidence:** `LightClusters.comp.hlsl:50-70`; `VulkanLights.cpp:81-83` already sizes a fixed segment per cluster; `:297-300` fill and barrier. Recorded 0.21 ms at 256 lights (V6a); derived about 0.84 ms at 1,024.
- **Fix (with V8, which rewrites the lists):**
  1. Write each cluster's indices into its fixed segment; delete the global counter, the fill, the first barrier and the `found` array.
  2. Upload each light's view-space center once. Measure before and after.
- **Effort:** S
- **Timing:** with V8
- **Overlaps:** none

#### CQ2-RLOOK-14 The Samples reference material shaders use the version-2 compatibility entry point

- **Severity:** low
- **Category:** readability (reference code teaches the legacy API)
- **Frequency:** n/a
- **Rule:** none
- **Sources:** RFX-14
- **Evidence:** `Stripes.hlsl:24`, `Wave.hlsl:28` call `RavenApplyLighting` (`Material.hlsli:657-671`, "what version-2 shaders called"), which skips normal, ORM and emissive maps and the material file's UV transform; `Stripes.hlsl:21` uses `input.UV * 2.0`.
- **Fix:** port `Stripes.hlsl` and `Wave.hlsl` to `RavenGetSurface` plus `RavenShade` (one file each); mark `RavenApplyLighting` compatibility-only. Both materials use default UV transforms and no slot textures, so the port should be pixel-identical (capture compare, expect 0 differing pixels).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-RLOOK-17
- **Panel discussion:** RLOOK withdrew the "small look change" note; no owner mention is needed.

#### CQ2-RLOOK-15 The material-shader prepass contract has two silent gaps: `alpha-cutoff` with a `shader` line is accepted and ignored, and a failed rebuild can leave scene and depth on different vertex programs

- **Severity:** low
- **Category:** slop (silent acceptance; hidden ordering)
- **Frequency:** per material load; per lit-vertex reload whose material rebuild fails
- **Rule:** 11, 3
- **Sources:** RFX-15 (new in round 2)
- **Evidence:** `MaterialFile.cpp:136-137, 148-149, 182-183`; `VulkanFrameRenderer.cpp:142-148, 824-852` (material shaders draw opaque in both passes, as V2 decided, `VisualQualityDesign.md:320`); `VulkanContext.cpp:813-853` (engine-vertex material entries get no own depth pipeline; on a failed rebuild the scene pipeline keeps the old `Color.vert` while `lit.Depth` uses the new one). No tracked material combines the two today.
- **Fix:**
  1. `MaterialFile.cpp`: reject `alpha-cutoff` together with `shader`, naming the V2 rule.
  2. `VulkanContext.cpp`: build a depth pipeline for every material shader from the same vertex words as its scene pipeline.
  3. Fix the `RecordDepth` comment.
- **Effort:** S
- **Timing:** step 1 now; steps 2-3 with CQ2-RRES-03 step 5
- **Overlaps:** CQ2-RRES-06, CQ2-RLOOK-03

#### CQ2-RLOOK-16 Game-facing shader includes export five unprefixed struct names

- **Severity:** low
- **Category:** readability (naming)
- **Frequency:** compile time of game material shaders
- **Rule:** none
- **Sources:** RFX-16 (new in round 2; it also cleared the HLSL style blind spot)
- **Evidence:** `Frame.hlsli:7` `FrameData`; `GpuScene.hlsli:6, 18, 39, 51` `ObjectData`, `MaterialData`, `MeshData`, `DrawCommand`, all reached through `Material.hlsli:13-15`. Lines 137 and 593 of `Material.hlsli` exceed 130 columns at tab width 4.
- **Fix:** with CQ2-RLOOK-08, rename to `RavenFrameRecord`, `RavenObjectData`, `RavenMaterialData`, `RavenMeshData`, `RavenDrawCommand` (one or two shader files per snippet; C++ mirrors keep their names).
- **Effort:** S
- **Timing:** with V7
- **Overlaps:** CQ2-RLOOK-08

#### CQ2-RLOOK-17 Vertex-offset motion is not tracked for TAA, and the hook documentation authors read does not say so

- **Severity:** low
- **Category:** readability (missing why in the contract docs)
- **Frequency:** per vertex per frame for offset materials
- **Rule:** 3
- **Sources:** RFX-17 (new in round 2)
- **Evidence:** only `Color.vert.hlsl:85-87` notes it; the hook docs at `Material.hlsli:129-138` do not. Wave (0.12 m, 2 rad/s) gives a derived 0.8 px per frame at 6 m, absorbed by variance clipping (`Temporal.frag.hlsl:138-142`); foliage at 1 m/s gives about 3.5 px, which smears.
- **Fix:**
  1. `Material.hlsli` comment: the offset's own motion is not tracked, so fast offsets soften under TAA.
  2. With V8's contract change: an additive `Time` in `RavenOffsetInput`, filled with the previous time when computing the previous position (Shaded pass only); port `Wave.hlsl`.
- **Effort:** S
- **Timing:** step 1 now; step 2 with V8
- **Overlaps:** CQ2-RLOOK-14

#### CQ2-RLOOK-18 Lighting data limits are written four times with two designer-visible behaviors, and one bad look value replaces the whole scene lighting

- **Severity:** medium
- **Category:** slop (duplicate limits, inconsistent data-error handling)
- **Frequency:** per frame (validation); per data error
- **Rule:** 1, 6
- **Sources:** VKR-11, CORE-1 steps 2-3 (limits part), RLOOK round-2 answer to CORE; CQ-X-07
- **Evidence:** kelvin range 1,000-40,000 at `GameSession.cpp:593` (drops the light silently, `:597`), `SceneLighting.hpp:88, 99` (throws; the whole lighting falls back), `LightUnits.hpp:17` (clamps, but never on an authored value: every `ColorFromTemperature` caller passes a validated one, `GameSession.cpp:607` after `:593`, `VulkanDrawQueue.cpp:39-40, 117` after `Validate`, `VulkanFrameRenderer.cpp:534-535` a constant 6500 and the validated white balance); EV100, compensation, adaptation, contrast and saturation literals inside `SceneLighting.hpp:84-101`; local-light limits inline at `GameSession.cpp:591-597`; `GameSession.cpp:631-644` replaces the whole `SceneLighting` with `SceneLighting{}` on any `Validate` failure, so one bad contrast or white-balance value also resets the camera's exposure (back to EV 15) and the look, replaces the sun with the default 100,000 lux noon sun, and drops the sky photograph and every local light; `Validate`'s `Normalize(Direction)` (`SceneLighting.hpp:102`) triggers the same full fallback for a zero sun direction; `LightingComponent.hpp:14-19` repeats `SceneLighting.hpp:62-70`'s defaults.
- **Why it matters:** designers get two different outcomes for the same mistake (a light silently dropped, or the whole lighting replaced with one log line), and V10's lighting guide must list these numbers. The silent drop at `GameSession.cpp:597` breaks FD-06's "a placeholder or a hidden object plus one log line" (`DataModelDesign.md:156-159`), and while a bad value persists the full fallback throws and catches every frame, against FD-06's "No per-frame throw and catch" (`DataModelDesign.md:61`).
- **Fix:**
  1. `LightUnits.hpp` (next contract batch, public): `MinKelvin`, `MaxKelvin`, the EV100 limits and the local-light limit table, each with a reason; `SceneLighting.hpp` uses them. Keep `ColorFromTemperature`'s clamp, with the new names, as a defensive guard on a public pure function.
  2. New private `Private/Renderer/SceneLightingBuild.hpp/.cpp`: `MakeLocalLight` and `LookFromCamera`, each returning an optional or an error per unit.
  3. `GameSession.cpp`: per-unit fallback with log-once, and non-throwing validation (proposal P6), so the per-frame throw and catch disappears rather than becoming three try/catch blocks: a bad light drops that light; a bad sun or sky (a zero sun direction included) falls back sun and sky only; a bad look falls back the look only. Never clamp authored values.
  4. V10: list every range in the lighting guide.
  (The material ranges move under CQ2-ASSET-07 step 4, so this finding's snippets stay in one subsystem.)
- **Effort:** S
- **Timing:** steps 2-3 with V7 (with CQ2-CORE-02); step 1 in the next contract batch; step 4 with V10
- **Overlaps:** CQ2-CORE-01, CQ2-CORE-02, CQ2-ASSET-07, CQ-X-07
- **Panel discussion:** RLOOK proposed the per-unit rule. The lead rules it delegated: it refines FD-06's log-once data-error tier, and nothing in a valid scene changes. RLOOK also rejected putting `LookFromCamera` beside the public component (contract weight); accepted.
- **Verification:** confirmed with corrections; severity medium -> medium because one look value already resets sun, sky, exposure and every local light, and the silent drop breaks FD-06. Corrected: two behaviors, not three (the clamp never sees authored values); the fallback replaces the sun rather than removing it and also resets exposure; added the FD-06 basis and the zero-direction case; the material ranges moved to CQ2-ASSET-07.

### 7.3 RRES: Vulkan resources, pipelines, shader interfaces

#### CQ2-RRES-01 Texture layout transitions name only the fragment stage while bindless textures are vertex-visible; `VulkanTexture`'s constructor is 169 lines

- **Severity:** low
- **Category:** readability (hidden ordering in synchronization; long function)
- **Frequency:** per texture load or reload
- **Rule:** 7
- **Sources:** VKR-8; endorsed by RFRAME and RRES
- **Evidence:** `VulkanTexture.cpp:171-173, 182-183` (destination stage FRAGMENT_SHADER only); `VulkanTextureDescriptors.cpp:38-43` (bindless images visible to vertex, fragment and compute); `VulkanUploadBatch.cpp:103-106` (closing barrier source ALL_TRANSFER, which does not chain after the layout transitions); `VulkanTexture.cpp:25-193` (one constructor doing validation, format queries, creation, upload and mips).
- **Why it matters:** a material whose vertex offset samples a texture reads it with no ordering against the transition. No shipped material does this today (`Wave.hlsl:17-23` samples nothing), hence low.
- **Fix:**
  1. `VulkanTexture.cpp`: destination `VERTEX_SHADER | FRAGMENT_SHADER` on both final transitions, with a one-line comment pointing at `VulkanTextureDescriptors.cpp:38`. Land it inside CQ2-RFRAME-01's before/after validation pair, with an ignored probe material that samples a texture in `RavenOffset`.
  2. With the next texture-format step (compressed formats, on their trigger): split into `ChooseLevels`, `CreateImageAndView`, `RecordContents`, `RecordMipChain`; cache the two RGBA8 format feature sets at device selection.
- **Effort:** S
- **Timing:** step 1 now; step 2 with the texture-format step
- **Overlaps:** CQ2-RFRAME-01, CQ2-BLD-13, CQ-VK-06

#### CQ2-RRES-02 The memory-barrier helper exists in four identical copies and compute-pipeline creation in three, beside dead and forwarding result wrappers

- **Severity:** medium
- **Category:** slop (duplicate helpers)
- **Frequency:** n/a (code shape); each new compute pass adds a copy
- **Rule:** 1
- **Sources:** VKR-2, RFRAME-8 items 2-3, RFX-6 (merged); CQ-VK-07, CQ-VK-02
- **Evidence:** `VulkanMesh.cpp:144-159`, `VulkanGpuScene.cpp:55-70`, `VulkanLights.cpp:34-48` (added `adcce4f`, after rule 1), `VulkanReadbackCompute.cpp:15-29` (added `f5c5be4`), line for line the same body; a fifth inline memory barrier of the same `VkMemoryBarrier2` plus `VkDependencyInfo` shape at `VulkanUploadBatch.cpp:103-118`; compute pipelines at `VulkanLights.cpp:128-142`, `VulkanReadbackCompute.cpp:167-184`, `VulkanGpuScene.cpp:72-92` (callers `:205-208`), whose failure handling already differs (GpuScene destroys a partial handle, Lights calls `CheckVulkanResult` directly, Readback adds a redundant `if (result != VK_SUCCESS)`); dead `CheckMeshResult` (`VulkanMesh.cpp:25-28`, grep: definition only); forwarders `CheckTextureResult` (`VulkanTexture.cpp:19-22`), `CheckSceneResult` (`VulkanGpuScene.cpp:50-53`); a real re-implementation with its own message format at `VulkanTextureDescriptors.cpp:19-23`; `CheckCreation` (`VulkanFrameRenderer.cpp:54-61`) is not a duplicate but the helper to move: it nulls the output handle on failure, then forwards; `ReleaseElement` repeats `WriteView` (`VulkanTextureDescriptors.cpp:195-203, 230-242`).
- **Why it matters:** V7 (GTAO) and V8 (bloom chain) are compute passes (`VisualQualityDesign.md:210`); without one helper they become copies six and seven. Rule 1 names exactly this case ("a barrier").
- **Fix:**
  1. New `Private/Renderer/Vulkan/VulkanCommands.hpp/.cpp` with `RecordMemoryBarrier`, `CreateComputePipeline(device, layout, words, label)` and `CheckCreation` moved from `VulkanFrameRenderer.cpp:54-60` (keeping its handle-nulling, which the GpuScene compute copy also implements); convert `VulkanLights.cpp` in the same snippet.
  2. Convert `VulkanReadbackCompute.cpp`; then `VulkanGpuScene.cpp` (delete `CheckSceneResult`); then `VulkanMesh.cpp` (delete `CheckMeshResult`); then `VulkanUploadBatch.cpp`'s inline barrier. One file each.
  3. `VulkanTextureDescriptors.cpp`: `ReleaseElement` calls `WriteView`; use `CheckVulkanResult`. `VulkanTexture.cpp`: delete `CheckTextureResult`.
  4. Optional, with the file's next edit: a member scratch vector for `VulkanEnvironment::Transition` (`VulkanEnvironment.cpp:169`). It allocates per environment rebuild (about 5-6 small vectors per frame only while the sun moves, derived), not every frame.
- **Effort:** S
- **Timing:** now, before V7
- **Overlaps:** CQ-VK-07, CQ-VK-02, CQ2-RFRAME-08, CQ2-RRES-13
- **Panel discussion:** three homes were proposed (`VulkanCommands`, `VulkanBarriers`, `VulkanDevice`); RFRAME and RRES accepted the lead's single `VulkanCommands.hpp/.cpp`, owned by RRES. Render-graph image transitions stay inside the graph.
- **Verification:** confirmed with corrections; severity medium -> medium because it breaks rule 1 in new code exactly where the rule names it, and the copies already drifted in failure handling. Corrected: `CheckCreation` is the source, not a duplicate; a fifth inline barrier added; the environment vector is per rebuild, so step 4 is optional.

#### CQ2-RRES-03 Graphics-pipeline creation is copied in four classes, and `VulkanColorPipeline`'s constructor grew to 194 lines with six modes and 13 positional parameters

- **Severity:** medium
- **Category:** slop (duplicate create-info; long function)
- **Frequency:** startup and per reload (8 lit pipelines, 10 full-screen, 3 per material shader); not per frame
- **Rule:** 1, 7
- **Sources:** VKR-1, RFRAME-5 (constructor-parameter part); CQ-VK-01
- **Evidence:** `VulkanFullscreenPipeline.cpp:11-119` (new, after the rules), `VulkanOverlayPipeline.cpp:13-135`, `VulkanDebugLinePipeline.cpp:13-129`, `VulkanColorPipeline.cpp:15-208` (137 lines at `1633f31`; edited by `2d68e43`, `e3b6ff2`, `f5c5be4`, `cfca9dd` without a split; six modes in scattered ifs at `:23, 100, 110, 126, 129-130, 135, 147`); copies drifted in failure handling (Fullscreen uses `CheckVulkanResult` with a label and throws `invalid_argument` on bad input; the others throw `runtime_error` with no label) and depth-format rules (depth optional in Fullscreen, required in DebugLine, not required in Overlay); one `VkPipelineLayout` and one vertex module per color pipeline (`:31-34, 157-170`), redundant though compatible; eight positional constructor calls with adjacent bools (`VulkanFrameRenderer.cpp:96-156`) and three more in the sprite factory (`:190-192`), so sprite reloads also use the positional constructor.
- **Why it matters:** V7 adds full-screen users and V8 a new color-pipeline variant (outline ID); each fix in one copy silently misses the others, and a swapped `cutout`/`depthClamp` pair compiles.
- **Fix:**
  1. New `VulkanGraphicsPipeline.hpp/.cpp`: `GraphicsPipelineDesc` with named fields and `CreateGraphicsPipeline`; one failure rule (`CheckVulkanResult`) and one depth-format rule; a small shared pipeline-layout owner limited to the lit set-0/1/2 layout (full-screen, overlay and debug-line pipelines use different set layouts and push ranges, so one owner for all of them would be speculative abstraction).
  2. Port `VulkanFullscreenPipeline` (and fold CQ2-RLOOK-12 step 1 into it).
  3. Port `VulkanDebugLinePipeline`, then `VulkanOverlayPipeline`.
  4. Port `VulkanColorPipeline`: one constexpr per-mode table instead of scattered ifs; the factory builds a named desc per call.
  5. `LitPipelineFactory`: one layout and one vertex module per build, co-owned by the bundles.
- **Effort:** M
- **Timing:** steps 1-3 before V7; steps 4-5 with V8 (rule 7)
- **Overlaps:** CQ-VK-01, CQ-VK-04 step 4, CQ2-RFRAME-05, CQ2-RLOOK-12
- **Verification:** confirmed; severity medium -> medium because the copies drifted and V8 adds a color-pipeline variant, while the cost is startup and reload only. Added: the sprite factory's positional calls.

#### CQ2-RRES-04 The 29-program shader registry lives in at least eight hand-kept sites with an unguarded positional table, and one full-screen shader edit re-bakes the environment maps for nothing

- **Severity:** medium
- **Category:** slop (registry duplicated; table that cannot reject a wrong row)
- **Frequency:** per program added (V7, V8); per edit of any full-screen program (development only)
- **Rule:** 1, 11
- **Sources:** VKR-4, RFRAME-7 items 2-3 (merged); CQ-RND-01
- **Evidence:** `ShaderLibrary.hpp:39-46` (29 programs), `ShaderLibrary.cpp:40-70` (positional `std::array<ProgramDesc, Count>`, no program or group field, no `static_assert`; a missing trailing row value-initializes to `{nullptr,...}` and `std::filesystem::path(nullptr)` at `:322, 362` is undefined behavior; a mid-list insert shifts every later program to the wrong `.spv`). The startup load (`:318-324`) is never interface-checked: `CheckProgram` runs only on watched candidates (`Watch(CheckProgram)` at `VulkanContext.cpp:1245`), so a same-stage shift loads silently. Classification sites: `cmake/RavenContent.cmake:52-89`, `VulkanContext.cpp:358-364` (`IsLitProgram`), `:512-605` (`CheckProgram`, default throws), `:640-670` (routing if-chain, logs and drops), `:608-617` (`GetEnvironmentPrograms`), `:619-625` (`GetLitShaders`), `:773-786` (a seven-entry array consumed by index at `:783-784`). `VulkanContext.cpp:713-726` rebuilds all ten full-screen pipelines (tone map, temporal, three SMAA, sky, four environment) for one edit, and `VulkanEnvironment::ReplacePipelines` (`VulkanEnvironment.cpp:101-120`) bumps the generation and clears the table, re-baking the BRDF table and sky maps on the next record.
- **Why it matters:** each V7/V8 program needs coordinated edits at every site, and a wrong table row loads the wrong shader silently. The re-bake is development-only and per edit: about 0.5 ms GPU once per frame slot for the computed sky (recorded, `VisualQualityDesign.md:415`), below 1.8 ms for a photograph because the upload is skipped (derived), against 212-286 ms from save to visible. That slow half is low; the registry alone carries the medium.
- **Fix:**
  1. `ShaderLibrary.hpp/.cpp`: each row names its `ShaderProgram` and `ReloadGroup`; a consteval check that row i is program i, has a source and has a group. Pair it with an interface check of the startup-loaded words (at least the stage kind), so a wrong row fails at startup, not only on reload.
  2. `VulkanContext.cpp`, `VulkanFrameRenderer.hpp`: `IsLitProgram` and the routing read the group through a switch whose default throws; the lit words array becomes a constexpr `{program, member pointer}` list. Keep the single Full-screen group: `ToneMapVertex` is the vertex program of all ten full-screen pipelines, including the four environment ones (`:612`), which is why they publish together (`:663`). Instead, call `m_Environment.ReplacePipelines` only when the candidates contain `ToneMapVertex` or an `Environment*` program (one condition).
  `RavenContent.cmake` stays a separate list (a missing `.spv` fails loudly at startup). The earlier step adding a `ToneMap.frag` edit to `Test-Windows3DLive.py` is dropped: `RenderingContentDesign.md:540` already records 0.1-0.7 ms per warm group, and a measurement-only addition to a tracked check does not guard behavior an upcoming change rewrites.
- **Effort:** M
- **Timing:** steps 1-2 before V7
- **Overlaps:** CQ-RND-01, AA2-HR-01
- **Panel discussion:** RFRAME challenged the slow half: the 5-20 ms hitch estimate contradicts the recorded 0.1-0.7 ms per group. Accepted; the slow part is the re-bake only, and the async move is dropped. RRES added the unguarded table, which raised the registry part's weight.
- **Verification:** confirmed with corrections; severity medium -> medium on the registry part alone (the re-bake is low). Corrected: at least eight sites; the re-bake cost is development-only and small; the per-pipeline group split would not work because `ToneMapVertex` is shared, so a one-condition fix replaces it; the live-check step is dropped.

#### CQ2-RRES-05 Shader-interface facts are repeated literals: the bindless pair seven times, binding 7 under two names, specialization IDs, vertex widths apart from formats

- **Severity:** medium
- **Category:** slop (duplicate interface facts)
- **Frequency:** n/a (checked per compile and reload)
- **Rule:** 1, 6, 11
- **Sources:** VKR-3 (environment offsets moved to CQ2-RLOOK-11); CQ-VK-04, CQ-RND-03 step 2
- **Evidence:** `{ {0,0,TextureArray}, {0,1,SamplerArray,2} }` at `LitShaderInterfaces.cpp:56, 90`, `VulkanContext.cpp:438, 454, 469, 483, 508` (the 2 is the private `SamplerCount`, `VulkanTextureDescriptors.hpp:65`); `RavenSceneParameterBinding` (`ShaderInterface.hpp:73`) and `RavenSceneMaterialValuesBinding` (`VulkanGpuScene.hpp:23`) both name binding 7; in `ReadMaterialParameters` (`ShaderInterface.cpp:455-476`) set 2 is hard-coded at `:462` and the first non-empty block is taken; specialization ID 1 literal at `ShaderInterface.cpp:483` (HLSL `Color.vert.hlsl:24`) and ID 0 at `VulkanColorPipeline.cpp:47` (HLSL `Sprite.frag.hlsl:7` and `Raven/Material.hlsli:162`); vertex `{location, width}` at `LitShaderInterfaces.cpp:43, 98, 122` vs formats at `VulkanColorPipeline.cpp:57-64`; SPIR-V magic `0x07230203` at `ShaderInterface.cpp:99`, `VulkanShaderModule.cpp:23, 39`; literal OpTypeImage operand indices at `ShaderInterface.cpp:248-252`; overlay and debug-line fragments unchecked (`VulkanContext.cpp:534-544`). Stale comment: `VulkanColorPipeline.cpp:45` calls spec constant 0 the cut-out of `Sprite.frag.hlsl` only, while lit material pipelines use it too (`VulkanFrameRenderer.cpp:104`) (rule 3; also CQ2-RRES-08).
- **Why it matters:** if binding 7 changes on one side, `ReadMaterialParameters` skips the block and returns `{}`, so materials silently lose their named values. Bindless-pair drift would be caught loudly on reload, not at startup.
- **Fix:**
  1. `ShaderInterface.hpp`: public `BindlessSamplerCount` and `BindlessImages()`; replace the seven sites.
  2. Keep one binding-7 constant in `ShaderInterface.hpp` under the GpuScene name (`RavenSceneMaterialValuesBinding`, plus a named scene set index) and delete the copy in `VulkanGpuScene.hpp`, which already includes `ShaderInterface.hpp` (the reverse would invert the dependency). Optional rule 11 polish: reject a second parameter block.
  3. Name `RavenCutoutSpecId` and `RavenOffsetBoundSpecId` with comments naming the HLSL lines.
  4. With CQ2-RRES-03 step 4: one vertex attribute table from which formats and interface inputs are derived.
  5. One `SpirvMagic`; named image-operand indices (`ShaderInterface.cpp:248-252`).
  6. Its own snippet, separate from the bindless move: interface checks for the overlay and debug-line fragments (CQ-RND-03 step 2; the overlay path is FD-31 UI, in scope, not 2D game work).
- **Effort:** S
- **Timing:** steps 1-3, 5 and 6 now; step 4 with CQ2-RRES-03
- **Overlaps:** CQ-VK-04, CQ-RND-03, CQ2-RLOOK-11, CQ2-RRES-08
- **Verification:** confirmed with corrections; severity medium -> medium because these are rule 1 and 6 violations in contract code with one silent failure mode. Corrected: exact spec-ID, magic and operand sites; step 2 keeps the constant where the include direction allows; the fragment checks are their own snippet.

#### CQ2-RRES-06 Shader dependency tracking: material compiles pay DXC's dependency pass and discard it, offset materials compile two programs in series, and every watched compile runs the scan serially

- **Severity:** medium
- **Category:** slow (redundant pass) and a developer-visible staleness (engine include edits; the documented known limit at `RenderingContentDesign.md:471`)
- **Frequency:** per material-shader save and load in development; per material shader at packaging (stage-player); per watched engine shader compile
- **Rule:** 3
- **Sources:** VKR-5; CQ-RND-13; BLD answer on parallel `execute_process`; ASSET implementation notes
- **Evidence:** `ShaderLibrary.cpp:279-285` always passes `-DDEPENDENCIES`; `cmake/CompileShader.cmake:9-19` runs the `-MF` pass as its own `execute_process`, then compile (`:20-27`) and validation (`:28-34`) in series; the normal build never sets it (`cmake/RavenContent.cmake:21-42`). DXC with `-MF`/`-MD` lists dependencies without compiling, at about 100 ms per program at watch start (`HotReloadDesign.md:130, 308`). `MaterialFile.cpp:193-216`, `AssetStore.cpp:66, 69` and `PlayerContent.cpp:142, 145` (stage-player) discard `Includes` (grep: only `ShaderLibrary.hpp:27`, `ShaderLibrary.cpp:212, 301`). Wave and Stripes reach `RavenShade` through `RavenApplyLighting` (`Material.hlsli:659-671`), so a live `Material.hlsli` edit leaves them stale. `AssetStore.cpp:66-69` (inside `DecodeShader`, `:42-92`) compiles fragment then vertex in series, gated on fragment success and `DeclaresVertexOffset`; no stop token reaches them (`MaterialFile.hpp:93-94`; `CompileHlsl` defaults it, `ShaderLibrary.hpp:34`; `SettledFileWatch::Import` ignores its own, `SettledFileWatch.hpp:72-76`). Measured 238 ms material save to publication against 300 ms, on Stripes, which has no offset (`RenderingContentDesign.md:531`, `scripts/Test-Windows3DLive.py:230`).
- **Why it matters:** derived: an offset material pays about 340 ms (238 + about 100), over the 300 ms target. V7 is expected to change `Raven/Material.hlsli` (AO and fog in `RavenShade`; `VisualQualityDesign.md:181, 202` specify only GTAO and fog, so this is inferred), so a running watched session keeps pre-V7 lighting on Wave and Stripes until each is re-saved. Captures are not affected: `scripts/Compare-Captures.py:102` starts a fresh `--no-watch` process per capture, which compiles material shaders from current source. Derived background cost at watch start: 29 programs x about 100 ms over two workers, about 1.45 s, with the scan's share unmeasured.
- **Fix:**
  1. `SettledFileWatch.hpp`, `AssetStore.cpp`, `ManagedAsset.hpp`: `DecodedAsset` gains an `Inputs` list; the watch updates its subscription's inputs after import (the `ShaderLibrary::Program::FollowIncludes` pattern, copying its `StartPaused`/`SetInputs` ordering, `ShaderLibrary.cpp:177-184`, so `SetInputs` never runs before the subscription pointer is stored). Shared with CQ2-ASSET-13.
  2. `MaterialFile.cpp/.hpp`, `AssetStore.cpp`: report the material's includes, filtering out the temporary wrapper (`ParseDependencies` returns it) and the scratch folder that `DecodeShader` deletes (`AssetStore.cpp:70`).
  3a. `SettledFileWatch.hpp` (`DecodeFile` at `:30`, `Import` at `:72`), `MaterialFile.hpp/.cpp`: pass the stop token through to the material compile functions.
  3b. `AssetStore.cpp`: run the vertex compile as a job beside the fragment one (smaller than splitting `CompileHlsl` into start and finish halves).
  4. Measure the `-MF` pass's share with `RAVEN_RELOAD_TRACE` first (it only preprocesses, so its cost is mostly process start-up); only then `cmake/CompileShader.cmake` (BLD): run the scan and the compile as one parallel `execute_process` pipeline with `RESULTS_VARIABLE`, validation still after the compile.
  5. Re-measure an offset material save.
- **Effort:** M
- **Timing:** steps 1-2 with V7, before its first `Material.hlsli` edit; steps 3-5 with V7
- **Overlaps:** CQ-RND-13, CQ2-ASSET-13, CQ2-BLD-10, AA2-HR-01
- **Verification:** confirmed with corrections; severity medium -> medium as contained iteration-speed and development staleness cost with no per-frame cost. Corrected: line ranges, a third caller (stage-player), the measurement's source, V7's `RavenShade` change is inferred, captures are not stale; step 3 split into two snippets; step 4 measured first; no longer a "V7 entry condition".

#### CQ2-RRES-07 Dead members and parameters left by M6B, VMA and B5, including two dead public camera headers

- **Severity:** low
- **Category:** slop (dead code)
- **Frequency:** n/a; the camera headers cost per game build (contract hash, PCH)
- **Rule:** none
- **Sources:** VKR-6; CQ-VK-08, CQ-VK-10, CQ-VK-12
- **Evidence (grep over RavenEngine, Games, Tests, scripts, cmake):** `VulkanTexture.hpp:31, 33` `GetFormat`, `GetLevels`; `VulkanColorPipeline.hpp:39` `Get`; `VulkanShaderModule.hpp:15` path constructor; `VulkanBuffer.cpp:20-26` uses `physicalDevice` only in a null check while 16 constructions pass it; `VulkanPhysicalDevice.hpp:24` `DescriptorIndexing` always true and `:25` `DrawIndirectCount` queried (`VulkanPhysicalDevice.cpp:33, 78, 267`) and never enabled or used, both logged as "M3 features" (`VulkanContext.cpp:281-282`); `PerspectiveCamera.hpp` and `OrthographicCamera.hpp` included only by `VulkanContext.hpp:11, 14`. RRES checked the no-2D rule: `OrthographicCamera.hpp` is the only 2D-era renderer leftover; the camera component's orthographic mode is a 3D mode and stays.
- **Fix:**
  1. Delete the dead members (ride CQ2-RRES-02's snippets where the files overlap).
  2. `VulkanBuffer.hpp/.cpp`: drop the `physicalDevice` parameter; update callers file by file.
  3. Remove `DescriptorIndexing`, `DrawIndirectCount` and the "M3 features" text (CQ2-RRES-13 folds its flag part into this step).
  4. Next contract batch: delete both camera headers and their includes; fix `VulkanContext.hpp:105` whitespace and add `<utility>` for `:127`.
- **Effort:** S
- **Timing:** steps 1-3 now; step 4 in the next contract batch
- **Overlaps:** CQ-VK-08, CQ-VK-12, CQ-VK-10

#### CQ2-RRES-08 Comments name the wrong user or describe finished steps: the cut-out specialization constant, a swapped declaration comment, the mesh barrier rationale

- **Severity:** low
- **Category:** readability (stale comments)
- **Frequency:** n/a
- **Rule:** 3
- **Sources:** VKR-7 (the `RenderWorldState.hpp` part moved to CQ2-RFRAME-09)
- **Evidence:** `VulkanColorPipeline.cpp:45` names only the sprite user of specialization constant 0, while lit materials use it too (`Material.hlsli:162`, `VulkanFrameRenderer.cpp:104`); `MaterialFile.hpp:89-94` (comment above the wrong declaration); `VulkanMesh.cpp:205-207` contradicts `VulkanMesh.hpp:37`.
- **Why it matters:** the cut-out comment is the one likely to cause a bug: a change to sprite cut-out would not know lit materials share ID 0.
- **Fix:** one snippet per file; the mesh comment goes with CQ2-RRES-09.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-X-03

#### CQ2-RRES-09 Mesh uploads record two or three global barriers per mesh, the first waiting on earlier frames' vertex input that retirement already rules out

- **Severity:** low
- **Category:** slow (over-broad GPU barriers)
- **Frequency:** per mesh or model part per load and reload
- **Rule:** none
- **Sources:** VKR-9; CQ-VK-06
- **Evidence:** `VulkanMesh.cpp:206-207, 219-221, 228-229`; ranges are reused only after retirement (`VulkanMesh.hpp:37`, `VulkanMesh.cpp:260-263`); the batch already closes with one barrier (`VulkanUploadBatch.cpp:103-116`); 3-argument `std::hypot` per vertex at `VulkanMesh.cpp:39`.
- **Why it matters:** derived: a 100-part model records 200-300 barriers in one batch. Synchronization validation never flags excess barriers, so this is a measured A/B.
- **Fix:**
  1. Measure `UploadGpu` for the Sponza load.
  2. `VulkanUploadBatch.cpp`: one transfer-to-transfer barrier when a batch opens.
  3. `VulkanMesh.cpp`: drop the geometry stages from the pre-copy barrier; copy-to-copy barrier only before a pool-grow copy; fix the comment.
- **Effort:** S
- **Timing:** later; before a measured slow model load
- **Overlaps:** CQ-VK-06, CQ2-ASSET-01

#### CQ2-RRES-10 The VMA seam keeps fixed property flags, so the upload ring and readbacks land in uncached system memory, and traced frames call a slow statistics walk

- **Severity:** low
- **Category:** slow (memory placement)
- **Frequency:** per frame (readback); per traced frame (statistics)
- **Rule:** none
- **Sources:** VKR-10; RRES memory-type answer; CQ-VK-07
- **Evidence:** `VulkanMemory.cpp:25-38` (`USAGE_UNKNOWN`, required HOST_VISIBLE|COHERENT only); readbacks at `VulkanGpuScene.cpp:553-557`, `VulkanReadbackCompute.cpp:103-111`; `VulkanMemory.cpp:108-114` calls `vmaCalculateStatistics` every traced frame (`VulkanContext.cpp:1030`); no heap budgets read anywhere.
- **Fix:**
  1. Now: log the chosen memory type and heap per access once at startup (it decides CQ2-RFRAME-04).
  2. `Access::Readback` with `VMA_MEMORY_USAGE_AUTO` and `HOST_ACCESS_RANDOM` for the two readbacks.
  3. Per-frame metric from `vmaGetHeapBudgets`; log budgets once per scene load.
  4. A ring-placement A/B (prefer device with sequential write) only after step 1, measured as `record_submit_ns` vs Prepare.
- **Effort:** S
- **Timing:** step 1 now; steps 2-3 with V7 or V10 if they add readbacks; step 4 with CQ2-RFRAME-04 step 3
- **Overlaps:** CQ2-RFRAME-04

#### CQ2-RRES-11 The validation-layer callback is not `noexcept` and calls `Log`, which can throw through the Vulkan loader

- **Severity:** low
- **Category:** slop (callback contract)
- **Frequency:** per validation message (Debug)
- **Rule:** 9
- **Sources:** VKR-12
- **Evidence:** `VulkanDebugMessenger.cpp:13-27`.
- **Fix:** mark `OnVulkanMessage` `noexcept` and wrap `Log` in `try`/`catch (...)` that drops the message (one file).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-X-05

#### CQ2-RRES-12 The render graph keeps both shadow atlases per frame slot: 235 MB of VRAM today, which V10's higher shadow quality would multiply

- **Severity:** low
- **Category:** slow (GPU memory)
- **Frequency:** resident for the session
- **Rule:** none
- **Sources:** VKR-13 (new in round 2; covers the lead's VRAM blind spot)
- **Evidence:** `VulkanRenderGraph.cpp:133-152` (every graph image per slot, dedicated); `VulkanFrameRenderer.cpp:411-414` (both atlases are graph images); 4096^2 D32 = 67.1 MB and 4096x3072 D32 = 50.3 MB; no pass reads the previous slot's atlas. Derived totals: about 0.41-0.43 GB of render targets at 1440p, plus GPU scene and Sponza textures (363 MiB measured from headers): about 1 GB, well inside 8 GB.
- **Fix (with V10, measured):**
  1. `VulkanRenderGraph.hpp/.cpp`: a "shared" image flag (one image for all slots, write-after-read dependency from the previous frame's last use).
  2. `VulkanFrameRenderer.cpp`: mark both atlases shared; measure GPU time on the field and Hall and VRAM through heap budgets; drop the change if frame time regresses.
- **Effort:** S
- **Timing:** with V10
- **Overlaps:** CQ2-RRES-10

#### CQ2-RRES-13 Vulkan device features are kept in three hand-synced lists, and three more `VkResult`-check and enumerate helper copies sit in the device bootstrap

- **Severity:** low
- **Category:** slop (duplicate lists and helpers)
- **Frequency:** startup; per device feature added (V7 and V8 add compute and storage-image passes that may need one)
- **Rule:** 1
- **Sources:** completeness critic (CRIT-4)
- **Evidence:** `VulkanPhysicalDevice.cpp:43-87` (`QueryFeatures` reads each bit), `:223-254` (the require list checks the same bits) and `VulkanDevice.cpp:62-81` (device creation enables the same bits again by hand; the six descriptor-indexing fields at `:67-72` mirror `QueryFeatures`). Helper copies that CQ2-RRES-02 does not list: `CheckSwapchain` and `EnumerateSwapchainValues` (`VulkanSwapchain.cpp:16-44`), `Check` and `Enumerate` (`VulkanPhysicalDevice.cpp:17-26, 89-112`), and `ReadInstanceExtensions` (`VulkanInstance.cpp:12-48`), each a `VK_INCOMPLETE` enumerate loop. (The always-true `DescriptorIndexing`, the unused `DrawIndirectCount` and the "M3 features" log are folded into CQ2-RRES-07 step 3.)
- **Why it matters:** a feature added to the require list but not to `VulkanDevice.cpp` passes selection, creation succeeds, and the first use is a validation error and undefined behavior on the device. The VulkanFrameTimeline file was sampled and is clean.
- **Fix:**
  1. `VulkanPhysicalDevice.hpp/.cpp`, `VulkanDevice.cpp`: one `FillRequiredFeatures(chain&)` used both to compare at selection and to fill the create chain (or one small table per feature struct, since the Vulkan 1.2 struct, the core struct and extension structs differ), so the step stays a small snippet.
  2. Add `EnumerateVulkan` to the `VulkanCommands.hpp/.cpp` home that CQ2-RRES-02 creates; port `VulkanSwapchain.cpp`, `VulkanPhysicalDevice.cpp` and `VulkanInstance.cpp` one file each, using `CheckVulkanResult` (this also closes CQ-VK-09's enumerate part).
- **Effort:** S
- **Timing:** step 2 with CQ2-RRES-02; step 1 before V7 adds a device feature
- **Overlaps:** CQ2-RRES-02, CQ2-RRES-07, CQ2-X-01, CQ-VK-09
- **Verification:** confirmed with corrections (completeness critic, verified separately); severity low -> low. Corrected: the flag and log removal duplicates CQ2-RRES-07 step 3; a required but not enabled feature does not fail `vkCreateDevice`; the layer-enumeration `VK_INCOMPLETE` point was dropped as practically unreachable.

### 7.4 CORE: runtime, host and diagnostics

#### CQ2-CORE-01 The V6 local-light gather can end the process on a legal scene edit or a non-finite world: its zero-length guard drifted from `Normalize`'s

- **Severity:** high
- **Category:** correctness (a drifted duplicate guard that ends the process on scene data)
- **Frequency:** per local light per frame (a correctness finding, not a cost)
- **Rule:** 1 (drifted duplicate limit), 5 (in spirit); FD-06
- **Sources:** CORE-1; reproduced by arithmetic by DATA; endorsed by RLOOK, GP, BLD
- **Evidence:** `GameSession.cpp:587-617` gathers local lights every frame inside `GameSession::Render` (called from `Application.cpp:747-753` under `StageBoundary::Render`); `:601-604` guards the raw forward and right columns with `Dot < 1.0e-12f` (strict, no finiteness test), `:605` normalizes forward and `:606` normalizes the orthogonalized right with no guard at all. `Transform.hpp:53-59` `Normalize` throws `std::invalid_argument` (a `logic_error`) at `!isfinite || <= 1e-12`; `Application.cpp:101-104` rethrows `logic_error` in every stage, and no other `try` sits in the loop, so it reaches main's `catch (const std::exception&)` (`RavenEngine.cpp:316-320`; `catch (...)` follows at `:321-325`), which logs and returns 1. DATA's reproduction (`Scene.cpp:86-112`): a spot light rotated 45 degrees about Z under a group with scale (1, 0, 1) gets world columns (0.7071, 0, 0) and (-0.7071, 0, 0); neither is all zero, so `HasCollapsedAxis` (`Scene.cpp:65-71`) is false (and even when true it only triggers recomposition, `:603-606`, never rejection); both pass the first guard, and the orthogonalized right is zero up to float rounding, so `:606` throws. No loader or component validator rejects zero scale. Second trigger: `Scene.cpp:646-649` deliberately keeps non-finite recomposed worlds with the comment "consumers skip non-finite worlds", but NaN and infinite columns pass the gather's `<` guard (NaN compares false; infinity is not below 1e-12) and then throw in `Normalize`, so overflowing nested scales end the process too. The light's `Position` is never checked either and flows into culling and `LookAtRH` (`VulkanLights.cpp:256, 274`) in the same Render stage.
- **Why it matters:** a common authoring move (hiding a group by zero scale), or a game write, ends the host with no crash report (see CQ2-CORE-03), against FD-06 tier 1 ("bad data gives a placeholder plus one log line", `DataModelDesign.md:18`) and against the code's own comment at `Scene.cpp:646-649`. Every other reader copes (RenderWorld, PickWorld, the audio listener, the camera catches `invalid_argument` at `GameSession.cpp:652-661`, and `JoltSupport::Decompose` has its own checked path); the gather is the outlier. Not critical: no v1 or M8 goal is blocked.
- **Fix:**
  1. Now, `GameSession.cpp` only: a file-local checked helper (the pattern of `JoltSupport.hpp:84-90`: one combined finiteness check, then squared length) used for both axes and for `light.Position`, so step 3 replaces one function, not two inline copies; skip the light and log once per entity (FD-06's one log line). This is a fourth hand-written guard before `TryNormalize` exists, accepted only because the public helper must wait for the rule 10 contract batch.
  2. With V7, if V7 edits `GameSession::Render` (CQ2-CORE-02 links them): move the gather into `MakeLocalLight` in the private `SceneLightingBuild` (CQ2-RLOOK-18).
  3. Next contract batch: `TryNormalize` and a named minimum length in `Transform.hpp` (CQ-API-10); convert the `GameSession` helper and the hand guards at `ShadowCascades.cpp:40` (Normalize at `:42`), `JoltSupport.hpp:88` and `Games/Samples/Source/FreeFly.cpp:46` (Normalize at `:47`).
- **Effort:** S
- **Timing:** step 1 now; step 2 with V7; step 3 in the next contract batch
- **Overlaps:** CQ-API-10, CQ2-DATA-09, CQ2-RLOOK-18, AA2-RT-01
- **Panel discussion:** DATA corrected one evidence line: the audio listener does validate its input (`AudioVoices.cpp:195-204`). DATA also argued against marking degenerate worlds in the world pass (per-entity cost on the 50k path, and descendants need the parent to recompose); the lead agrees. Readers check, and CQ2-DATA-09 states the contract.
- **Verification:** confirmed with corrections; severity high -> high because a legal edit or game write ends the session, though no v1 or M8 goal is blocked. Corrected: guard-site wording and line ranges; added the non-finite second trigger that contradicts `Scene.cpp:646-649`; rule 6 dropped (1e-12 is an epsilon); step 1 also checks `Position`, logs once and uses one file-local helper.

#### CQ2-CORE-02 `GameSession::Render` nearly doubled (99 to 191 lines) through V4-V6; the camera look is hand-copied and two more lease-lookup copies were added

- **Severity:** medium
- **Category:** readability (long function; mirror copied by hand)
- **Frequency:** per frame (the function); V7 and V8 add fields here
- **Rule:** 7, 2, 1
- **Sources:** CORE-2; CQ-CORE-11, CQ-CORE-16; RLOOK placement challenge
- **Rule note:** rule 2 fits only loosely: `SceneLook` converts types (the `ExposureMode` enum to a bool, `CameraToneMapper` to a `uint32`) and adds the resolved grading table, so it cannot hold the camera component whole; moving the copy into `LookFromCamera` relocates it. Rules 7 and 1 carry the finding.
- **Evidence:** `GameSession.cpp:520-710` (191 lines; the old document measured 99 at `456-554`): camera choice (`:525-538`), listener and audio (`:539-545`), exposure and look (`:546-574`), lighting and sky (`:575-583, 619-630`), local lights with validation (`:584-618`, unnamed limits at `:591-596`: 1.0e9 lumens, 1.0e5 range, 1,000-40,000 K, 1.57 rad, 100 m radius, 1,000 m size; rule 6), `Validate` (`:631-644`), `DrawFrame` (`:645-663`), the reload-presented log (`:667-680`) and picks (`:684-708`); `:556-564` copies nine fields into `SceneLook`; six FindAsset-then-TryUseAsset copies (`:373-375, 426-428, 439-441, 447-449, 568-570, 625-627`; net growth one: the `GatherSprites` copy was deleted with B5, and the V5 grading-table and V4 sky copies were added), three (`:426, 439, 447`, audio and sound events) with no kind check. `Scene::TryUseAsset` (`Scene.cpp:713-749`) already does the find, the kind check and the log-once latch.
- **Why it matters:** rule 7 requires the split in the next step that edits it. V4 sky, V5 look and V6 lights all landed here; that V7 (GTAO, height fog, `VisualQualityDesign.md:202`) adds fields here is derived but plausible.
- **Fix (in V7's series, behavior-preserving):**
  1. Replace each of the six pairs with one `Scene::TryUseAsset` call (optionally through a one-line helper that binds `m_Project.GetCatalog()`); this is CQ-CORE-16's unlanded fix and needs no new lookup logic.
  2. Extract `SelectCamera()` and `UpdateListener(camera)`.
  3. After CQ2-RLOOK-18 creates `SceneLightingBuild`: extract `BuildLighting(camera)` calling `LookFromCamera` and `MakeLocalLight` from it, not from the public component header, with the named local-light limits; fog becomes its own small struct.
  4. Extract `QueuePicks` (with CQ2-CORE-12) and the reload-presented log.
- **Effort:** M
- **Timing:** with V7
- **Overlaps:** CQ-CORE-11, CQ-CORE-16, CQ2-RLOOK-18, CQ2-GP-04, CQ2-X-02
- **Verification:** confirmed with corrections; severity medium -> medium because V4-V6 nearly doubled a per-frame function that V7 likely edits. Corrected: the lookup count's net growth; step 1 reuses `Scene::TryUseAsset`; rule 2 only loosely; added the unnamed local-light limits; step 3 depends on CQ2-RLOOK-18.

#### CQ2-CORE-03 FD-06's fatal tier ends the player's game with no crash report or message: main catches every exception and returns 1

- **Severity:** medium
- **Category:** behavior gap (against the intent of ReleaseDesign R2 and C3)
- **Frequency:** per fatal error (rare; player-visible)
- **Rule:** none (FD-06's fatal tier, "Log and end the process", `DataModelDesign.md:165`, is met literally; the finding extends it to "and write a C3 report")
- **Sources:** CORE-4 (revised to a one-file fix in round 2)
- **Evidence:** `RavenEngine.cpp:316-325` catch blocks log and return 1; `Application.cpp:97-104, 111-112` rethrow `bad_alloc`, `logic_error` and non-data Render errors (such as device loss), so an engine invariant or device loss in a player build closes the window with no C3 message and no Crashes folder; the error does reach the log file. The crash handler sees only unhandled SEH exceptions and SIGABRT: `OnAbort` raises the Raven code (`Win32Diagnostics.cpp:249-252`; installed at `:296-298`), and the C3 message is at `:197-207`. `logs` is declared outside the try (`RavenEngine.cpp:189`), so the session is still alive in the catch and an abort there reaches the handler. `DataError.hpp:9-10` says only that a `logic_error` "ends the process", which it does; `Assert.hpp:10-11` promises a report for `RAVEN_ASSERT`, which aborts (`Log.cpp:218-223`) and does get one.
- **Why it matters:** a player whose game hits an engine invariant or device loss sees the window close with no message and no report, which is the case owner decisions O2 and C3 were made for.
- **Fix:**
  1. `RavenEngine.cpp`: in player builds (where `ShowCrashMessage` is set, `:305`) both catch blocks log the error and call `std::abort()`, so the existing handler writes the dump and log and shows the unchanged C3 message. Developer runs keep `return 1`. Trade-off, stated in the comment: aborting in main's catch loses the throw-site stack in the dump; not catching in player builds would keep it but skip the unwind-time user-data save (FD-06, `DataModelDesign.md:180`), which has already run by the time main's catch executes. The logged `what()` carries the cause.
  2. Nice-to-have ordering, not a blocker: CQ2-CORE-04 step 1 first, so the crash log copy includes recent problems.
- **Effort:** S
- **Timing:** before the M8 joint review (with the open R3 hand check)
- **Overlaps:** CQ2-CORE-04, CQ2-BLD-07
- **Panel discussion:** delegated, not an owner question: the player-visible text is exactly C3's, and C3's wording already covers a crash that ends the game. It is still a player-visible change (a crash dialog where the window used to close silently), so the joint-review notes name it as delegated (section 11(b)).
- **Verification:** confirmed with corrections; severity medium -> medium because the case is rare but player-visible and is the one R2, O2 and C3 exist for. Corrected: no comment promises a report (recategorized from slop to a behavior gap, rule 3 dropped); `ShowCrashMessage`, C3 message and `OnAbort` line numbers; CQ2-CORE-04 is not a prerequisite.

#### CQ2-CORE-04 The crash report's log copy can miss the lines the logger thread holds in flight, and `Log.hpp` promises the whole log

- **Severity:** low
- **Category:** slop (comment promises more than the code does)
- **Frequency:** per crash, only when the logger thread is mid-batch at the moment of the copy (estimate: rare)
- **Rule:** 3
- **Sources:** CORE-5
- **Evidence:** `Log.cpp:124-146` (the writer swaps the queue into a local batch under the lock, writes outside it and flushes after the whole batch); `Log.cpp:156-185` (`WriteCrashLog` copies the file on disk and the queue only); `Log.cpp:218-223` (assert logs, notifies the logger at `:215`, then aborts); `Log.hpp:30-32` promises "this run's log up to the crash"; `Log.cpp:199-201` keeps the last 32 problems in `History` under the same mutex. The window is narrow: the abort goes through `OnAbort`, `RaiseException`, `Filter`, `SetEvent` and a writer wake-up, and `WriteReport` (`Win32Diagnostics.cpp:160-175`) first creates the report folder (`:163`) and writes the minidump (`:164`) before copying the log (`:172-173`), so the logger normally flushes the assert line long before. A miss needs the logger thread descheduled or a large in-flight batch; nothing in the repo shows a missing line (`ReleaseDesign.md:122` records a report from a failed `RAVEN_ASSERT` probe, without saying whether its line was missing).
- **Fix:**
  1. `Log.cpp`: `WriteCrashLog` also copies `History` under the lock and appends a "Recent problems" block (duplicates possible, stated in its header). Update `Log.hpp:30-32` to say exactly what the copy holds (rule 3; the essential part).
  2. Optional: flush the ofstream after each line during the crash copy, or keep the writer's in-flight batch in `LogState` until flushed (this adds lock traffic to every batch to close a rare window).
- **Effort:** S
- **Timing:** with CQ2-CORE-03
- **Overlaps:** CQ2-CORE-03
- **Verification:** overstated; severity medium -> low because the handler's ordering (folder, dump, then log copy) makes the window narrow and no missing line is recorded. Corrected: the "most likely for an assert" clause removed; line ranges; step 2 made optional; no longer a prerequisite.

#### CQ2-CORE-05 `ParallelFor` now runs on the per-frame path, but AA2-PERF-05 never landed: the last finisher notifies a counter on a finished stack frame, `Submit` can throw mid-batch, and idle workers spin an unmeasured 4,000 PAUSE

- **Severity:** low
- **Category:** correctness (formally undefined behavior, benign on the head platform) and slow (unmeasured spin)
- **Frequency:** per frame: once per depth bucket larger than 1,024 entities in the world pass (`Scene.cpp:656-670`) plus once in the render-world sync (`RenderWorld.cpp:292`), and in `TextSystem.cpp:662` on frames with glyph misses; per fixed step (Jolt); per asset burst
- **Rule:** 3, 6, 9
- **Sources:** CORE-6 (step 1 widened in round 2), GP-3 (JoltJobs part); CQ-GP-08; AA2-PERF-05 (steps 2-3, due "before B4" and overdue; not a new architecture finding)
- **Evidence:** `JobSystem.hpp:64-79` (stack `Batch`; the last finisher does `fetch_sub` then `notify_all` at `:73-74`, while `Wait`, `JobSystem.cpp:116-127`, can see 0 and return in between, so `batch` dies before the notify); `JobSystem.cpp:50-81` (`Submit`/`SubmitRange` push into a deque under the lock, not `noexcept`; a `bad_alloc` mid-`SubmitRange` leaves queued items pointing at an unwinding stack batch, reachable only on `bad_alloc`, which the stage boundary rethrows to end the process anyway, `Application.cpp:97-99`); `JoltJobs.cpp:48-58` (`AddRef` before a throwing `Submit`); `TextSystem.cpp:563-564` (the same notify-after-decrement pattern; its owner waits only at teardown, `:240`) and `:574` (`new GlyphJob` before a throwing background `Submit`, leaked if it throws); `JobSystem.cpp:13-14, 137-139` (`SpinLimit = 4000`, "about 10-20 microseconds", no measurement in `JobSystemDesign.md`); `JobSystem.hpp:18-27` (the user list omits the world pass, the render-world sync and the asset loads, `AssetStore.cpp:443`; "work that blocks keeps its own threads" is contradicted by `RunLoad`'s file I/O on a background job, `AssetStore.cpp:196`).
- **Why it matters:** the notify-after-return is formally undefined behavior at frame rate, but on MSVC `notify_all` is `WakeByAddressAll` on the address with no dereference and waiters tolerate spurious wakes, so the practical effect is benign on Windows. The spin's cost (estimate 35-120 us per worker per burst: 4,000 x about 40-140 cycles at about 4.7 GHz) and any GPU-clock effect on the laptop's shared power budget are speculative until measured.
- **Fix:**
  1. `JobSystem.hpp/.cpp`: a `Done` flag stored after the notify so the batch outlives it (AA2-PERF-05 step 2; also `TextSystem.cpp:563-564`). In `SubmitRange`, catch inside the lock, pop the items this call pushed (no worker can have taken them while the lock is held) and rethrow; `ParallelFor` can then catch and run every index inline. This keeps AA2-PERF-05 step 4's "replace the queue with a ring only if measurement still shows queue cost".
  2. `JoltJobs.cpp`: for the single-item Jolt `Submit`, reserve or catch and roll back the `AddRef`, keeping Jolt's contract (a reject path, rule 9) rather than running a Jolt job inline inside `QueueJob`, whose re-entrancy (barriers, dependency counters) is unexamined; then mark the five overrides `noexcept` (CQ2-GP-03). `TextSystem.cpp:574`: undo the `new` if `Submit` throws.
  3. `JobSystem.hpp` comment: list the per-frame users and the asset loads; state that background jobs may block, bounded by the background limit.
  4. Measurement gate, no change before the data (AA2-PERF-05 step 3): CPU utilization and GPU clock on the field and Hall with a time-based spin (about 20 us, named); record in `JobSystemDesign.md`.
- **Effort:** S
- **Timing:** steps 1-3 now; step 4 before V10's measurements
- **Overlaps:** AA2-PERF-05, CQ-GP-08, CQ2-GP-03, CQ2-X-05
- **Verification:** confirmed with corrections; severity medium -> low because the undefined behavior is benign on MSVC, the mid-batch throw needs an already-fatal `bad_alloc`, and no cost is measured. Corrected: the per-frame call count; line ranges; added the TextSystem sites; the notify and spin parts are overdue AA2-PERF-05 steps; step 1 uses a smaller rollback instead of a ring with inline execution.
- **Panel discussion:** ASSET showed the "DXC compiles starve frame jobs" clause was overstated: shader decodes reach the job system only through `Request` at Background priority, the background limit leaves a worker for frame jobs, and the poll sleeps. That clause is dropped; CQ2-ASSET-02 now keeps shader decodes off Frame priority.

#### CQ2-CORE-06 In development the reload service keeps a private copy of every watched asset's bytes and re-reads all of them every 2 s

- **Severity:** medium
- **Category:** slow (O(total) resident memory and per-audit copies)
- **Frequency:** every 2 s on the watcher thread, plus resident memory for the session; development only, not on the frame path
- **Rule:** none (rule 8 covers per-frame and per-step code; this is AA2-HR-04, open)
- **Sources:** CORE-7; verified by ASSET; CQ-CORE-06; AA2-HR-04
- **Evidence:** `ReloadService.cpp:313-338` (`:315` sets the audit flag, `:335` skips the metadata shortcut, `:338` reads full content; `:384` waits the audit interval when idle); the read is shared per pass through the `ReadCache` (`:76-77, 96-100`), but `:100` copies the cached vector into each state's snapshot, `:351` compares in full, and each subscription keeps its own copy as `Observed` (`:186, 633`); per-part copies from load time (`AssetStore.cpp:99` copies the bytes; `:327-333` builds the `SettledFileWatch` and moves them in; `SettledFileWatch.hpp:43-44` makes them the `Baseline`; in development `GameSession.cpp:79-80` watches meshes and textures); `Sponza.gltf.ravenasset` has 103 parts on one 167,176-byte file; the 40 ms poll while importing (`:324-327, 384`). The full re-read every 2 s itself is owner decision D3 A (`HotReloadDesign.md:110, 306, 382, 409`: the audit catches edits that keep size and timestamp); the waste is the resident bytes and the per-subscription copy. Root cause of the re-read: Windows change notifications carry no file names (`Win32DirectoryWatch.cpp`).
- **Why it matters:** derived on the local download (Sponza content is downloaded and untracked): about 17 MB of `.gltf` copies (103 x 167 KB) plus about 43 MB of Sponza textures, so about 60 MB resident and about 60 MB copied and compared every 2 s for Sponza if all its textures are loaded. It grows with every 4K PBR set M8 adds. AA2-HR-04 was due before B5-B7.
- **Fix (ReloadService.cpp snippets):**
  1. `Observed` keeps digests, sizes and times instead of bytes; read and hash once per file per pass, nothing resident, no per-state copy; compare by digest (CQ2-X-06's in-memory digest, kept apart from persisted hashes per rule 4). This keeps D3's full 2 s audit, now cheap.
  2. A budgeted round-robin audit is not adopted: at about 4 MiB per pass it would stretch D3's 2 s detection of timestamp-preserving edits to about 30 s for Sponza (derived: 60 MB / 4 MiB is about 15 passes x 2 s), which reverses an owner decision on designer-visible behavior; it would need an owner question.
  3. With ASSET: one subscription per source file (CQ2-ASSET-01 step 5).
  4. Wake the watcher when an import ends; keep the short poll only while states are still settling (`:360, 364`). Record watcher CPU and process memory on Sponza before and after.
- **Effort:** M
- **Timing:** before the next milestone (it should have preceded B5-B7); after CQ2-X-06 step 1
- **Overlaps:** AA2-HR-04, CQ-CORE-06, CQ2-ASSET-01, CQ2-ASSET-13, CQ2-X-06
- **Verification:** confirmed with corrections; severity medium -> medium as a development-only background cost, not on the frame path. Corrected: `ReadCache` and watch-construction lines; rule 8 dropped; the 2 s re-read is owner decision D3 A; the scale is about 60 MB with textures; step 2's budgeted audit dropped because it would reverse D3; step 4 keeps the settle poll.

#### CQ2-CORE-07 Log rotation, crash-report rotation and the user-data damaged-file rename are the same "stamp a name, keep newest N" code written three times

- **Severity:** low
- **Category:** slop (duplicate helper)
- **Frequency:** startup, per crash, per damaged profile
- **Rule:** 1, 6
- **Sources:** CORE-8 (widened in round 2)
- **Evidence:** `Log.cpp:84-115`, `Win32Diagnostics.cpp:107-135` (two "name order is age order" comments, unnamed `attempt <= 100`); `UserData.cpp:194-200` (unbounded copy loop).
- **Fix:** `Core/RotatingFolder.hpp/.cpp` with `PruneOldest` and `ReserveStampedName` (named attempt limit); use it in `Log.cpp`, `Win32Diagnostics.cpp`, `UserData.cpp`, one per snippet.
- **Effort:** S
- **Timing:** when either file is next edited (CQ2-CORE-04, CQ2-BLD-07)
- **Overlaps:** CQ2-BLD-07, CQ2-CORE-13

#### CQ2-CORE-08 Host-only `LogSession` was added to the contract-hashed, game-PCH `Log.hpp`, so host-only logging changes rebuild every game

- **Severity:** low
- **Category:** slow (iteration: needless contract changes)
- **Frequency:** per edit of `Log.hpp`
- **Rule:** 10
- **Sources:** CORE-9; confirmed by BLD; CQ-X-08
- **Evidence:** `Log.hpp:24-53`; only `Log.cpp`, `Log.hpp` and `RavenEngine.cpp` use it (grep); `cmake/RavenGame.cmake:46-48` puts `Log.hpp` in every game PCH.
- **Fix:** with AA2-CORE-03's host include root (or the next contract batch), move `LogSessionDesc` and `LogSession` to a host-only header; update `RavenEngine.cpp`.
- **Effort:** S
- **Timing:** next contract batch
- **Overlaps:** AA2-CORE-03, CQ-X-08

#### CQ2-CORE-09 Leftovers in host and session: dead includes and members, a usage line missing an option, a duplicated seed, an unnamed salt, and a `noexcept` function that logs

- **Severity:** low
- **Category:** slop (dead code, stale text)
- **Frequency:** n/a
- **Rule:** 1, 3, 6, 9
- **Sources:** CORE-10; CQ-CORE-07, CQ-CORE-08
- **Evidence:** `GameSession.cpp:9, 29, 31` (unused includes); `RavenEngine.cpp:181-183` (usage omits `--determinism-check`); seed at `GameSession.cpp:102` and `GameSession.hpp:165`; salt `0xA5A5A5A5DEADBEEF` at `:396`; `SetSimulationPaused` (`:234-239`); `Application.hpp:35` key list; dead `GameModule::GetLastError`, `GameSession::GetSimulationSeed`, `UserDataService::GetRoot` (grep).
- **Fix:** one snippet per file (includes, `SeedFromOs()`, named salt, wrapped log; usage line; delete the dead members).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-CORE-07, CQ-CORE-08

#### CQ2-CORE-10 Every game-system call looks up its stats by name in a `std::map<std::string>`

- **Severity:** low
- **Category:** slow (per-call hash/compare)
- **Frequency:** per system per fixed step and per frame
- **Rule:** 8
- **Sources:** CORE-11; AA2-PERF-09
- **Evidence:** `GameModule.cpp:417-454` (a name lookup per call, and a failure string built only on failure; the empty `std::string failure;` does not allocate); the stats map is `std::map<std::string, GameSystemStats, std::less<>> Stats` (`:246`), whose nodes are stable by the standard and whose entries persist across activations (`:534-535`).
- **Why it matters:** derived 2-6 us per frame for Arena's about 20 systems; it is the host pattern game developers read.
- **Fix:** `GameModule.cpp`: cache a `GameSystemStats*` in `LoadedSystem` at activation; build the failure string only in the catch blocks.
- **Effort:** S
- **Timing:** with the next `GameModule` edit (AA2-HR-06 step 1)
- **Overlaps:** AA2-PERF-09

#### CQ2-CORE-11 `Application.cpp` (865 lines) does six jobs and `Run` keeps growing (444 to 495 lines); the scheduled pure moves did not land

- **Severity:** medium
- **Category:** readability (long function, file with several jobs)
- **Frequency:** n/a (every frame-loop change goes through it)
- **Rule:** 7
- **Sources:** CORE-12 (step 0 added in round 2); CQ-CORE-05, AA2-CORE-02
- **Evidence:** `Application.cpp` (865 lines): `:52-74, 151` frame metrics and sample; `:76-148` StageBoundary; `:155-165` UiPreview; the orphaned `DrawDeveloperOverlay` comment at `:167-168` above the DeterminismCheck comment (`:169`) and class (`:172-328`); `:330-367` overlay; `:370-864` Run (495 lines; 444 at `1633f31`), with the frame loop at `:481-790`, the inline Extract at `:720-742` (comment `:720-723`, `boundary.Run(StageBoundary::Extract)` at `:724`) and three CSV writers at `:791-861`. No `FrameTrace.cpp`, `DeterminismCheck.*` or `DeveloperOverlay.*` exists; 16 commits edited the file since `1633f31`, all after the rules, and none split `Run`.
- **Fix (pure moves):**
  0. `GameSession::Extract(RenderWorld&, JobSystem*)` holding `Application.cpp:720-742` (GameSession.hpp/.cpp, Application.cpp). A near-pure move with renamed captures: `renderer`, `scene`, `catalog`, `workers` and `metrics` become `m_Renderer`, `GetScene()`, `GetCatalog()`, a `JobSystem*` parameter and `GetFrameMetrics()`.
  1. `Core/DeterminismCheck.hpp/.cpp`; move the orphaned comment (this is also CQ-CORE-08 step 3; do it once).
  2. CSV writers into `FrameTrace.cpp` (with CQ2-RFRAME-02 step 4).
  3. `UiPreview` and the overlay into `Core/DeveloperOverlay.hpp/.cpp`.
  4. Later: CQ-CORE-05's gameplay-mode switch with AA2-CORE-02.
- **Effort:** M
- **Timing:** steps 0-3 with the next change that edits `Run` (likely V10's quality settings, an inference: `VisualQualityDesign.md:189, 205` do not say so). They are the overdue AA2-CORE-02 step 4 and CQ-CORE-04 step 2 moves, scheduled during M6B, so landing them earlier is not a new polish pass under rule 7. Step 4 with AA2-CORE-02.
- **Overlaps:** CQ-CORE-04, CQ-CORE-05, CQ-CORE-08, CQ2-X-02, CQ2-BLD-04
- **Verification:** confirmed with corrections; severity medium -> medium because `Run` is the frame loop every frame-path change edits and it keeps growing despite scheduled moves. Corrected: the Extract range; step 0 is a near-pure move; the comment ranges; timing tied to the next `Run` edit or recorded as overdue moves.

#### CQ2-CORE-12 The render path's pick runs a full single-threaded world pass per left press, though the frame's pass already ran

- **Severity:** low
- **Category:** slow (redundant pass)
- **Frequency:** per left-button press on a drawn frame
- **Rule:** 8
- **Sources:** CORE-13, ECS-1 step 5 (merged)
- **Evidence:** `GameSession.cpp:478-480` ("normally a no-op") and `:684-704` (once per press); `Application.cpp:719` runs the frame pass before Render with no transform writes between; floor 0.37-0.52 ms at 100k (`DataModelDesign.md:690`).
- **Fix:** `GameSession.hpp/.cpp`: a private `PickPresented` that skips the pass, used by Render's loop; the public `Pick` keeps the pass for tools; fix the comment.
- **Effort:** S
- **Timing:** with CQ2-CORE-02 step 4
- **Overlaps:** CQ2-CORE-02, AA2-PERF-02

#### CQ2-CORE-13 UserData: the persisted header layout is unmarked and copied by a tool, `Encode` is quadratic in records, and the damaged-file loop is unbounded

- **Severity:** low
- **Category:** slop (persisted format unmarked; duplicate reader)
- **Frequency:** per user-data save; per damaged-file recovery
- **Rule:** 4, 1, 6
- **Sources:** CORE-14 (new in round 2; covers the UserData blind spot)
- **Evidence:** `UserData.cpp:21-30, 76-80` (header and checksum, no "never change" mark); `RavenSceneTool.cpp:42-59` copies the header parser and skips the version check; `UserData.cpp:306-330` rebuilds a section's values per added row; `:194-200` unbounded loop; `:211-227` linear `Read` per call (Arena calls it per frame, CQ2-GAME-06).
- **Fix:**
  1. Mark the header, offsets and checksum hash "file format; never change"; name the offsets once.
  2. With CQ2-DATA-03 step 3: export `DecodeUserDataBytes` for the tool.
  3. Group records before writing each section once.
  4. Bound the rename through CQ2-CORE-07's helper.
- **Effort:** S
- **Timing:** steps 1-2 now; 3-4 with the next UserData edit
- **Overlaps:** CQ2-DATA-03, CQ2-CORE-07, CQ2-X-06

#### CQ2-CORE-14 Per-step and per-phase buffers throw away their capacity: `FixedGameplayStep` resets the running tick with `= {}`, and `SceneCommands::Apply` exchanges four buffers for empty ones

- **Severity:** low
- **Category:** slow (hot-path allocation)
- **Frequency:** per fixed step (60 Hz default, up to 4 per frame on catch-up, `Application.cpp:28`) and per phase end that has commands
- **Rule:** 8
- **Sources:** completeness critic (CRIT-5)
- **Evidence:** `FixedGameplayStep.hpp:94-103` (`BeginStep` swaps `m_Pending` into `m_Running.Records` and assigns `Input` and `Actions`) and `:105-110` (`ConsumeStep` does `m_Running = {}`, freeing the Events, Actions and Records storage so the next step re-allocates it; `m_Pending` loses its capacity through the swap); call chain `Application.cpp:590-609`. `SceneCommands.cpp:104-107` `std::exchange`s `m_Commands`, labels, values and types for empty vectors, so all four re-grow from zero on every `Apply` that has commands, and `:108` constructs a `std::set<std::string>` (MSVC allocates its sentinel node) per call; `Apply` runs after every fixed step and after Update (`GameSession.cpp:399-402`) and returns early with no commands (`:97-98`). The per-record byte vector in `Push` (`FixedGameplayStep.hpp:151-155`) is already the open CQ-GP-11 step 2. Neither site is in CQ2-X-07's list or the AA2-PERF-09 inventory. The buffers are declared in the public `SceneCommands.hpp:82-84`.
- **Why it matters:** estimate: a few allocations per fixed step; for a burst of N commands, about 4 x log2(N) growth steps (derived; about 40 for 1,000). Small against the owner-accepted 1.6-2.0 ms for 1k spawn plus despawn at 100k, but it breaks rule 8 in code that FD-48 level 2 replay will run per tick.
- **Fix:**
  1. `FixedGameplayStep.hpp`: in `ConsumeStep`, clear `m_Running`'s containers (`Input.ClearTransientState`, `Actions.clear`, `Records.clear`) instead of `= {}`; records still live for one tick only, because `BeginStep`'s swap replaces them. Say so in the comment.
  2. `SceneCommands.cpp` only (no public-header change): at the end of a successful `Apply`, clear the local vectors and swap them back into the members if the members are still empty, so capacity survives and a failing command still cannot apply twice; create the `reported` set lazily on the first report. (Member scratch buffers would need the public `SceneCommands.hpp` and the contract batch.)
  3. Add both sites to the AA2-PERF-09 inventory in the same commits.
- **Effort:** S
- **Timing:** with the next edit of each file
- **Overlaps:** CQ2-X-07, AA2-PERF-09, CQ-GP-11
- **Verification:** confirmed with corrections (completeness critic, verified separately); severity low -> low. Corrected: the per-record vector and byte arena are CQ-GP-11 step 2, not new; label strings are moved, not reallocated; step 2 avoids the public header.

### 7.5 DATA: ECS, scene and tools

#### CQ2-DATA-01 `Scene::UpdateWorldTransforms` is a 152-line per-frame function of three by-reference lambdas with an unstated pool re-fetch rule and per-call allocations

- **Severity:** medium
- **Category:** readability (long function, hidden ordering) and slow (allocation)
- **Frequency:** per frame (twice on frames where interpolation blends); the first pass after each load adds every entity serially
- **Rule:** 7, 8, 6
- **Sources:** ECS-1 (step 5 moved to CQ2-CORE-12)
- **Evidence:** `Scene.cpp:528-679` (152 lines; last edited by FD-27, `736c84c`, after the rules); `findWorld` captures a local `PoolView` by reference (`:542-546`) and is called at `:573, 596, 635`, including from workers, while `apply` reassigns `worlds` (`:631, 644`). `:622` already says positions are found again after each change and `:548-550` say runs only read the pools and leave structural changes to the calling thread; what no comment says is that worker lambdas share the `worlds` variable `apply` reassigns, which is safe only because `ParallelFor` (`:670-674`) completes before `apply` (`:675-676`). `:657, 668-669` allocate the follow-up buffer per call; `:641-644` re-fetch the pool per added entity (`WorldTransformComponent` is transient, `TransformComponent.hpp:63`, so every entity goes through `Added` on the first pass after a load); `RunLength = 1024` has no reason (`:656`).
- **Why it matters:** this is the 50k per-frame path (0.93-1.02 ms, p95, all moving, `RenderingContentDesign.md:587`), run every frame (`Application.cpp:719`) and again on blended frames (`:760`), and three planned changes edit it (AA2-ECS-03, AA2-PERF-02 step 5, AA2-PERF-01). Its threading contract lives in closure captures. The slow part is negligible: steady state makes one follow-up allocation per call (about 49 entries at 50k; the inner vectors stay empty when nothing is added or dropped), well under 1 us; the re-fetch estimate (about 2 ms at 20 ns each, derived) applies once per 100k load, about 0.3% of the recorded 0.66 s load, and `Registry::Add` itself costs more. The medium rests on readability and the planned edits.
- **Fix:**
  1. `Scene.cpp`: for `Added` entries, call `m_Registry.Add` directly without `findWorld` (they were absent during the run, and each index appears in only one list); process `Recomposed` before `Added` as today; re-fetch `worlds` once at the end of `apply`, because the next depth's runs read it. Re-run the FD-27 bit-identity probe (`RenderingContentDesign.md:576-577`) for this step too.
  2. `Scene.cpp` only: the run and apply bodies become file-local functions over a local `WorldPass` struct of references, with the "never during ParallelFor" rule stated on the apply function; no public-header change.
  3. Member scratch follow-ups (same idiom as CQ2-RFRAME-12 step 4). This touches the public `Scene.hpp`, so it rides the next contract batch, in the same series as AA2-ECS-03.
  4. A reason line for `RunLength` citing the FD-27 record.
  Re-run the FD-27 probe after each step.
- **Effort:** M
- **Timing:** step 1 now; steps 2-4 with the next world-pass edit (step 3 in that contract batch)
- **Overlaps:** AA2-ECS-03, AA2-PERF-01, AA2-PERF-02, CQ2-RFRAME-12, CQ2-X-07
- **Verification:** confirmed with corrections; severity medium -> medium on readability and the three planned edits, not on cost. Corrected: the unstated rule is narrower than claimed; the slow part is negligible; `findWorld` call sites; step 1 stated safely; step 2 needs no public header.

#### CQ2-DATA-02 raven-project 3 settings are parsed in one place, written by two hand-kept writers and committed by a hand-copied field list

- **Severity:** medium
- **Category:** slop (duplicate writer, unnamed limits)
- **Frequency:** per project publish, packaging and upgrade
- **Rule:** 1, 2, 6
- **Sources:** ECS-2
- **Rule note:** `Commit` is a hand-copied field list over the same type, not a mirror struct, so rules 1 and 6 carry the finding more than rule 2.
- **Evidence:** settings parser `SceneProject.cpp:142-158` (header check `:137-141`); writers `ProjectUpgrade.cpp:118-128` (settings at `:121-125`) and `PlayerContent.cpp:116-121` (`1c31745`, 2026-11-27 11:44, after the rules commit at 10:46); hand commit `SceneProject.cpp:296-311` (three swaps, two hand assignments); header literal four times (`SceneProject.cpp:139-140`, `ProjectUpgrade.cpp:68, 118`, `PlayerContent.cpp:116`); limits 10-480 Hz (`:145`) and 16-4194304 (an unnamed lambda at `:152`, error text `:154-155`). The writers have already drifted: `PlayerContent.cpp:118` writes `FixedStepRate` through `ostream` default precision (6 significant digits) while `ProjectUpgrade.cpp:122` uses `std::format("{}")` (shortest exact form), so a rate with more than six significant digits is rounded in packaged games only. Nothing catches a dropped setting: `StagePlayerContent` decodes its own output (`:173`) without comparing settings, and `CheckSame` (`ProjectUpgrade.cpp:40-60`) compares assets and scene order only.
- **Why it matters:** a new project setting missed in `PlayerContent` makes packaged games silently run with the default, and the formatting drift already exists.
- **Fix:**
  1. Private `Scene/ProjectText.hpp`: the header constant, named limits with reasons, `AppendProjectSettings` formatting with `std::format` (shortest exact form). If it is not inline it needs `RAVEN_API`, because the tool compiles its own sources and links RavenCore (the `ContentIndex.hpp:47-103` pattern).
  2. `ProjectUpgrade.cpp` and `PlayerContent.cpp` call it. Make `CheckSame` and the generated-manifest decode in `StagePlayerContent` also compare `FixedStepRate` and `Physics`, which catches the failure mode without a new tracked test.
  3. Next contract batch: a `ProjectSettings` struct committed whole.
- **Effort:** S
- **Timing:** steps 1-2 now; step 3 in the next contract batch
- **Overlaps:** CQ2-DATA-03, CQ2-DATA-10
- **Verification:** confirmed with corrections; severity medium -> medium, strengthened by the existing formatting drift between the two writers. Corrected: parser range; rule 2 is a stretch; step 1 formats with `std::format` and may need `RAVEN_API`.

#### CQ2-DATA-03 Tools re-implement engine helpers and the copies drifted: an unversioned user-data parser, file limits that disagree with the engine, and path text through `path::string()`

- **Severity:** medium
- **Category:** slop (drifted duplicates)
- **Frequency:** n/a (tool runs, packaging)
- **Rule:** 1, 6
- **Sources:** ECS-3, ASSET's CQ-DATA-09 sites (merged); CQ-DATA-09
- **Evidence:** `RavenSceneTool.cpp:42-59` re-parses the 24-byte user-data header and checks magic and checksum but skips the version check (`UserData.cpp:77-78` rejects versions other than 1); scene limit `1 << 30` at `RavenSceneTool.cpp:31`, `PlayerContent.cpp:95`, `ProjectUpgrade.cpp:20`, `SceneSession.cpp:21`, `scripts/Windows3DSmoke.cpp:232`; project limit 1 MiB (`RavenSceneTool.cpp:142`) vs 4 MiB (`SceneProject.cpp:29`, `ProjectUpgrade.cpp:19`); sidecar reads with the 4 MiB `ProjectLimit` at `ProjectUpgrade.cpp:108` vs `MaxSidecarBytes` 64 KiB (`ContentIndex.cpp:28`); 1 MiB text limits at `PlayerContent.cpp:107, 109, 144` vs `ContentIndex.cpp:31-32` (private names) vs `AssetStore.cpp:37` (64 MiB, same files); `AssetStore.cpp:60` 4 MiB; unnamed limits (rule 6, not duplicates) at `TextSystem.cpp:178, 192` (ICU data, fonts); `GenericPathToUtf8` re-implemented at `ProjectUpgrade.cpp:23-27` (which already includes `Core/PathText.hpp`) and `PlayerContent.cpp:34-38`; `input.string()` at `RavenSceneTool.cpp:170, 183` (against the M7 rule).
- **Why it matters:** the concrete risk is the unversioned user-data parser, which will mis-decode once user data reaches version 2, plus rule 1 drift in limits. The 1 MiB vs 4 MiB project mismatch is latent (a raven-project 3 file holds only settings and the scene order). The `input.string()` calls break the M7 rule but cannot throw here: `input` comes from narrow `argv` in the active code page (`RavenSceneTool.cpp:87, 125`; no UTF-8 activeCodePage manifest exists), so characters outside that code page are already lost before the tool sees them.
- **Fix:**
  1. Private `Core/FileLimits.hpp` (`MaxSceneBytes`, `MaxProjectBytes`, `MaxSidecarBytes`, `MaxTextAssetBytes`, `MaxShaderSourceBytes`, each with a reason); use in `SceneSession.cpp`, `SceneProject.cpp`, `ContentIndex.cpp`, `AssetStore.cpp`.
  2. Same names in `RavenSceneTool.cpp`, `PlayerContent.cpp`, `ProjectUpgrade.cpp` (project limit settles at 4 MiB; `ProjectUpgrade.cpp:108` uses the shared sidecar limit).
  3. Export `DecodeUserDataBytes` (with `RAVEN_API`, since the tool links RavenCore) from a private UserData header, reusing the anonymous `Parse` at `UserData.cpp:71-83`; the tool calls it.
  4. `PathToUtf8`/`GenericPathToUtf8` (for rule consistency), `ComponentTraits` for the type name, `Files::ReadText` for apply. Making tool paths outside the active code page work would need `wmain` or a UTF-8 manifest for RavenSceneTool, a separate Windows-quality item this step does not imply.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-DATA-09, CQ2-ASSET-07 (model limits), CQ2-CORE-13
- **Verification:** confirmed with corrections; severity medium -> medium on rule 1 drift and the unversioned parser. Corrected: the non-ASCII throw scenario is refuted (narrow argv); the project-limit mismatch is latent; added the sidecar-limit drift and a fifth scene-limit copy; the TextSystem limits are rule 6, not duplicates.

#### CQ2-DATA-04 `SceneProject::Decode` (169 lines) was edited after the rules without being split; `SceneSession::Update` (103 lines) is over the limit; one scene lookup by ID is written twice

- **Severity:** low
- **Category:** readability (long functions, duplicates)
- **Frequency:** per project publish and per scene reload or switch (not hot)
- **Rule:** 7 (for `Decode` only), 1, 6
- **Sources:** ECS-4; CQ-DATA-12
- **Evidence:** `SceneProject.cpp:78-246` (v2 and v3 branches interleaved at `:97-104, 137-182`; 99 of its 169 lines from `1c31745`, 2026-11-27 11:44, after the rules at 10:46, plus 10 from `eaf8fca`); `SceneSession.cpp:170-272` (five modes, about four levels deep; backoff 200/2000 ms unnamed at `:237-238`, its 2 s cap documented at `:123`; last changed in `a2f6673`, 2026-11-27 00:24, before the rules, and the file has had no commit since `1b0608e`, so `Update` is carried over, not a rule 7 miss); four `find_if` scene lookups (`:45-48` optional-or-first, `:90-93` over a candidate list, and the same lookup over `Project.GetScenes()` at `:145-148` and `:181-184`, each preceded by a needless copy of the span into a `std::vector<SceneDescription>`, `:144, 180`).
- **Fix:**
  1. `SceneSession.cpp`: `FindScene(AssetId)` returning an iterator or pointer into `Project.GetScenes()`, used at `:145-148` and `:181-184` only, dropping the vector copies; named backoff constants.
  2. Split `Update` into `SwitchScene`, `TakeUpdates`, `PublishPendingProject`, `ReloadPendingScene` when a step next edits it (none is scheduled, so it is not listed as a rule violation in the fix plan).
  3. Split `Decode` into text parsing, per-version record parsing, content scan, ordering and source checks with its next edit.
- **Effort:** M
- **Timing:** step 1 now; steps 2-3 with the next edit of each function
- **Overlaps:** CQ-DATA-12, CQ2-X-02, CQ2-DATA-10
- **Verification:** confirmed with corrections; severity medium -> low because both functions run per publish or reload, not hot, there is no bug evidence, and splitting waits for the next edit. Corrected: only `Decode` was edited after the rules; four lookup sites of which two share one lookup; nesting is about four levels.

#### CQ2-DATA-05 Scene teardown is O(entities x component types) and every `Encode` and `ToText` copies the whole `SceneFile`

- **Severity:** low
- **Category:** slow (O(total))
- **Frequency:** per scene replace, restart, quick-load, reload; per quick-save and user-data write; per tick in the determinism check
- **Rule:** none
- **Sources:** ECS-5 (pool count verified by DATA at 27-28)
- **Evidence:** `Scene.cpp:146-150` and `Registry.cpp:400-425`; `SceneFile.cpp:609-610` (`Encode`) and `:674-675` (`ToText`, from `:672`) copy then normalize, so every `Encode` and `ToText` copies the whole `SceneFile`.
- **Why it matters:** estimate 6-27 ms per 100k teardown (lower end likelier: creation-order walk), and about 15 MB extra per 100k quick-save.
- **Fix:**
  1. Time `~Scene` and `Encode` at 100k first.
  2. Sort entities at the end of `Capture`; copy and normalize only when unsorted.
  3. If teardown exceeds about 10 ms: a private `DestroyOwned(sceneId)` walking each pool once (next contract batch).
- **Effort:** S
- **Timing:** later (measure first)
- **Overlaps:** CQ-DATA-03, CQ-DATA-11

#### CQ2-DATA-06 `SceneSession` checks the project fingerprint twice on the main thread per publish

- **Severity:** low
- **Category:** slow (redundant O(content files) walk)
- **Frequency:** per project publish, which follows every content save today
- **Rule:** none
- **Sources:** ECS-6, ASSET-4 step 4 (merged)
- **Evidence:** `SceneSession.cpp:209` then `:101` call `IsCurrent` in the same update; each walks the content tree (`SceneProject.cpp:289`, `ContentIndex.cpp:520-551`).
- **Why it matters:** negligible today (15-30 files); at 4,096 assets each walk is an estimated 20-80 ms.
- **Fix:** `SceneSession.cpp`: drop the call at `:209` (the check at `:101` covers it and resets on failure the same way).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-ASSET-04

#### CQ2-DATA-07 Dead or duplicated small APIs in Scene and Registry, including a check that cannot trigger

- **Severity:** low
- **Category:** slop (dead code, check that cannot trigger)
- **Frequency:** n/a
- **Rule:** 1
- **Sources:** ECS-7 (restated in round 2); CQ-DATA-02, CQ-API-07
- **Evidence:** `Scene::GetAsset` (`Scene.hpp:84`, `Scene.cpp:751`): grep over the whole repo except ThirdParty finds only the uncompilable `scripts/Windows3DSmoke.cpp:200-201`; a correct repair of that file would use `FindAsset`/`TryUseAsset`. `Scene.cpp:734-735` `!m_Store` cannot trigger (a null store already produced its error at `:728`). `IsSameFieldType` (one caller), `ComponentSchema::FindField` (test-only), `Scene::Owns` forwarder, "requires a live entity" check written three times, double schema lookup in `Registry::Add<T>`, virtual `~Scene`, unused `<limits>`.
- **Fix:**
  1. `Scene.cpp` now: delete the impossible check; use `RequireOwned`; fold `Owns`.
  2. Next contract batch, after CQ2-BLD-04 deletes the smoke: delete `GetAsset`; un-export `IsSameFieldType`; port the test to `MatchSources` and retire `FindField`; single lookup in `Add<T>`; CQ-API-07 leftovers.
- **Effort:** S
- **Timing:** step 1 now; step 2 in the next contract batch
- **Overlaps:** CQ-DATA-02, CQ-API-07, CQ2-BLD-04
- **Panel discussion:** DATA withdrew "no caller" after the lead's grep found the smoke call; GAME and BLD agree the function becomes dead with the smoke.

#### CQ2-DATA-08 Misleading comments and unmarked format offsets in scene code

- **Severity:** low
- **Category:** readability (stale comments, unmarked persisted layout)
- **Frequency:** n/a
- **Rule:** 3, 4
- **Sources:** ECS-8; CQ-DATA-12
- **Evidence:** `TransformInterpolator.hpp:14-19, 40` omit movers; `LocalLightComponent.hpp:40-41` restates the renderer's eight shadowed lights in a public comment; `SceneFile.cpp:496-511` hand-codes header offsets that mirror `Encode` (`:612-625`); `FormatVersion` and section kinds (`:24-26`) are unmarked.
- **Fix:**
  1. `TransformInterpolator.hpp`: name movers; fix the wrap.
  2. `SceneFile.cpp`: name the header layout once for `Encode` and `ReadSceneFileId`; mark the version and section kinds "file format; never change".
  3. With V10's contract batch: `LocalLightComponent.hpp` points to the doc instead of a number.
- **Effort:** S
- **Timing:** steps 1-2 now; step 3 with V10
- **Overlaps:** CQ-DATA-12, CQ2-X-03

#### CQ2-DATA-09 The rule that world matrices may be non-finite or degenerate lives only in a private comment; the public header promises a plain world matrix

- **Severity:** low
- **Category:** readability (missing contract)
- **Frequency:** n/a (contract; the failing reader runs per light per frame)
- **Rule:** 3
- **Sources:** ECS-9 (new in round 2)
- **Evidence:** `Scene.cpp:646-647` ("consumers skip non-finite worlds"; collapsed and parallel axes are kept too, `:605-612`); `TransformComponent.hpp:25-27` says only "host-managed world matrix".
- **Why it matters:** game developers will build directions from these columns; the next reader repeats CQ2-CORE-01.
- **Fix:**
  1. `Scene.cpp:646-647`: name all three cases and the non-throwing rule.
  2. Next contract batch, with `TryNormalize` (CQ2-CORE-01 step 3): one sentence on `WorldTransformComponent`.
- **Effort:** S
- **Timing:** step 1 now; step 2 in the next contract batch
- **Overlaps:** CQ2-CORE-01, CQ-API-10

#### CQ2-DATA-10 Four hand-copied line readers for the `raven-*` text formats have drifted, and the persisted bus names are a positional copy of the enum

- **Severity:** medium
- **Category:** slop (drifted duplicates of persisted-format readers)
- **Frequency:** per asset or project load and per reload of those files; persisted formats
- **Rule:** 1
- **Sources:** completeness critic (CRIT-2)
- **Evidence:** four copies of the same loop (getline, strip `#`, `istringstream` with the classic locale, a `raven-X N` header, a `line N` error prefix): `ContentIndex.cpp:86-154` (raven-asset: naive comment strip, no trailing-token check, unknown keys only warned, a repeated `id` or `kind` silently overrides); `MaterialFile.cpp:50-171` (raven-material: naive strip, rejects a repeated setting through `seen`, `:87-89`, rejects extra tokens, `:169-171`); `SoundEvent.cpp:24-135` (raven-sound, `ParseSoundEvent` 112 lines: naive strip, a repeated `volume`/`pitch`/`bus` line silently overrides, rejects extra tokens, `:121-123`); `SceneProject.cpp:49-65, 115-192` (raven-project: the only quote-aware strip; `fixed-step` may be set twice; tolerant of unknown records by design, FD-10, comment at `:184`). `SoundEvent.cpp:79` hard-codes `{ "Master", "Music", "Effects", "Dialogue", "Ambience", "Interface" }` matched to `enum class AudioBus` (`Sound.hpp:13-22`) by position, beside a separate `AudioBusCount = 6` with no `static_assert` (`git grep AudioBusCount` shows only uses); the limit-rule names are a hand-written if-chain (`SoundEvent.cpp:98-107`). CQ2-DATA-02 covers only the project writers and CQ2-ASSET-07 only importer limits.
- **Why it matters:** each new format or persisted field (look and fog settings may be persisted by V7 or later) picks one of four behaviors; CQ2-ASSET-15 is one drifted copy already able to lose data. `.ravensound` files store bus names, so a bus inserted into the enum without the same edit to `SoundEvent.cpp:79` silently maps every name after the insertion point to the wrong bus, and a forgotten count edit would size the mixer arrays wrong (`AudioMixer.hpp:154-155`).
- **Fix:**
  1. A shared private `Core/TextFormat.hpp/.cpp` (from CQ2-ASSET-15 step 1) gains a small `LineReader`: quote-aware comment strip, classic locale, header and version check, `line N` prefix, `ExpectEnd()` for extra tokens, an optional seen-key set, and per-format unknown-key behavior as a parameter (SceneProject's tolerance is deliberate). Port `ContentIndex.cpp` (one file).
  2. Port `SoundEvent.cpp` and reject repeated settings; then `MaterialFile.cpp`; then `SceneProject.cpp` (one file each).
  3. Now, one file: a `static_assert(std::size(names) == AudioBusCount)` in `SoundEvent.cpp`. Next contract batch: define the bus names as one `constexpr std::array` beside the enum in `Sound.hpp` (contract-hashed, rule 10), and `SoundEvent.cpp` reads it.
- **Effort:** M
- **Timing:** step 1 now (with CQ2-ASSET-15); the `static_assert` now; port each other reader with its next edit; the `Sound.hpp` table in the next contract batch
- **Overlaps:** CQ2-DATA-02, CQ2-ASSET-07, CQ2-ASSET-15, CQ-MEDIA-05
- **Verification:** confirmed with corrections (completeness critic, verified separately); severity medium -> medium. Corrected: the bus impact needs the name table not to be updated (names, not indices, are stored); SceneProject's tolerance of unknown records must stay a per-format parameter; the `Sound.hpp` edit is a contract-batch item, with a one-file `static_assert` stopgap now.

### 7.6 ASSET: assets, content index, models, text and UI

#### CQ2-ASSET-01 Every model part re-reads and re-parses the whole model file at load and on every save, and each part has its own watch on the same file

- **Severity:** medium
- **Category:** slow (redundant pass)
- **Frequency:** per model part per scene load; per model part per save of the model; plus per-part baselines re-copied every 2 s audit
- **Rule:** none (rule 8 covers per-frame and per-step code; this is a load- and reload-time redundant pass)
- **Sources:** ASSET-1; CORE endorsement on memory; CQ-DATA-06
- **Evidence:** `ContentIndex.cpp:434-435` (each part is its own Mesh asset on the same source); `AssetStore.cpp:284` (read per part), `:99` (whole-file copy per part), `:323-335` (one `SettledFileWatch` per part on the same source); `GltfModel.cpp:481-500` (`Load` per part: `cgltf_parse`, `cgltf_load_buffers`, `cgltf_validate`, `:69-84`), `:36-55` (each buffer read into a vector, then memcpy'd into a malloc block); `FbxMesh.cpp:188-210` (same pattern); each part's subscription keeps its own baseline (`SettledFileWatch.hpp:43-46`), and the 2 s audit copies the shared cached read into every part's snapshot and compares it (`ReloadService.cpp:96-100, 331-351`). Sponza: 103 parts, `Sponza.bin` 9,528,220 B, `Sponza.gltf` 167,176 B; MetalRoughSpheres.glb 11,221,356 B with 5 parts.
- **Why it matters:** derived: one Sponza load reads and copies 103 x 2 x 9,528,220 B = 1.96 GB (about 0.98 GB read into vectors plus 0.98 GB memcpy) and parses 103 x 167,176 B = 17.2 MB of JSON; one save queues 103 full decodes; MetalRoughSpheres holds and re-copies 5 x 11.2 MB = 56 MB every 2 s. No Sponza load time is recorded. Sponza and Materials are visual check scenes with no load-time budget: V10's exit check and budgets cover the showcase scenes Overlook and Hall (`VisualQualityDesign.md:195, 205, 220-231`), which use only the sample cube and sphere (`:248`). This is a cost to the development load and reload loop, not an M8 goal.
- **Fix:**
  1. Measure Sponza and Materials: scene request to first frame, and the slowest frame after saving `Sponza.gltf`, in Release; record in `VisualQualityDesign.md`.
  2. `ModelFile.hpp/.cpp`: `DecodeModelParts(bytes, path, parts)` parses once.
  3. Optional: `GltfModel.cpp` reads straight into the malloc'd buffer, through a shared `Files` helper rather than a second reader beside `Files::ReadBinary` (rule 1); after step 2 it saves only one copy per model load.
  4. After CQ2-ASSET-02's `AcquireAll` batch: `AssetStore.cpp` groups part records by source during preload and decodes once.
  5. `AssetStore.cpp`, `ManagedAsset.hpp`: one watch per source file shared by its parts. Today the watch covers only the `.gltf` (`AssetStore.cpp:327`), so saving only `Sponza.bin` never reloads; the shared watch is the natural place to add a model's buffer files as inputs (CQ2-ASSET-13).
- **Effort:** M
- **Timing:** step 1 now; steps 2-5 as development-iteration work after the step 1 measurement (not an M8 gate)
- **Overlaps:** CQ-DATA-04, CQ-DATA-06, CQ2-CORE-06, CQ2-ASSET-02, CQ2-ASSET-13
- **Panel discussion:** rated high in round 1 on estimates; ASSET accepted medium until step 1 records a number.
- **Verification:** confirmed with corrections; severity medium -> medium as a development load and reload cost, not an M8 goal. Corrected: V10 does not measure Sponza or Materials; rule 8 dropped; arithmetic shown; per-part baselines added; step 3 optional; step 4 depends on CQ2-ASSET-02.

#### CQ2-ASSET-02 Scene preload decodes every asset one at a time on the calling thread

- **Severity:** medium
- **Category:** slow (serial decode)
- **Frequency:** per scene load and switch, per referenced asset
- **Rule:** 3 (the design note claims otherwise)
- **Sources:** ASSET-2 (revised); RRES and DATA answers; CQ-DATA-04
- **Evidence:** `GameSession.cpp:52-73` (`LeaseAssets`) leases one ID at a time through `Scene.cpp:699-711` and `m_Store->Acquire`; `AssetStore.cpp:388-409` (`Acquire`) calls `Impl::Load`, which reads and decodes on the calling thread (`:276-284`); only `Request` (`:411-454`) submits work to the job system; the scene is built on the main thread (SceneSession's watcher only returns bytes, `SceneSession.cpp:31`). Synchronous preload is a recorded decision: FD-22 "Keep preloading at scene load" (`RenderingContentDesign.md:30, 143, 149, 498`: "Scene loads keep preloading every reference synchronously"). `VisualQualityDesign.md:211` says decoding runs on the job system "as today's assets do", which is true for runtime `Request` loads and wrong for scene preload (rule 3). The first scene is built inside the `GameSession` constructor (`GameSession.cpp:79-92`), before `Application.cpp:397` calls `session.SetWorkers(&workers)`, so at startup the store has no workers.
- **Why it matters:** the issue is that the decode is serial, not that it is synchronous. Estimate 0.7-1.4 s of serial JPEG decode for Sponza's 69 images (71 Mpx, at about 50-100 Mpx/s single-threaded), plus CQ2-ASSET-01's parsing, as a frozen frame on scene switches (the first scene loads during startup). One upload batch already takes all of a scene's resources today (`VulkanContext.cpp:1017` is the only submit), so GPU creation is not the risk; peak host memory rises to about 0.55 GB (derived: 71 Mpx x 4 B = 284 MB of RGBA8, x 4/3 for mips is about 379 MB of staging, plus the encoded-byte copies at `AssetStore.cpp:99`) unless decoded bytes are freed as each resource is created.
- **Fix (keeping FD-22's frame-synchronous contract; only the decode becomes parallel):**
  1. `AssetStore.hpp/.cpp`: `AcquireAll(catalog, ids)` runs reference checks, decodes in parallel at Frame priority except `.hlsl` material shaders (Background priority or the calling thread: they block 100-240 ms on DXC), creates each GPU resource as its decode completes while keeping slot order by ID, and frees decoded bytes after creation. It keeps `Acquire`'s rule of finishing a still-loading background asset on the calling thread (`AssetStore.cpp:404-407`).
  2. `Application.cpp`, `GameSession.hpp/.cpp`: give the job system to the session before the first scene loads (pass it to the constructor, or call `SetWorkers` before the session builds), or `AcquireAll` falls back to serial at startup.
  3. `GameSession.cpp`: two batches, scene refs then the expanded material and sound dependencies (depth one). Dedupe across both; run the named kind-conflict check over the union; report failures in ID order.
  4. `Scene.cpp`: a batch `UseAssets`.
  5. Fix `VisualQualityDesign.md:211` in the same commit; measure before and after.
- **Effort:** M
- **Timing:** measurement now (with CQ2-ASSET-01 step 1); build on that measurement (V10 does not measure Sponza load time)
- **Overlaps:** CQ-DATA-04, AA2-RT-05, CQ2-CORE-05, CQ2-ASSET-01
- **Verification:** confirmed with corrections; severity medium -> medium. Corrected: synchronous preload is FD-22's decision and stays; the design-note line is half true; the 0.55 GB arithmetic; the first scene loads before workers exist (a new step); timing tied to the measurement, not V10.

#### CQ2-ASSET-03 glTF and FBX name paths follow different persisted rules, and the glTF rule breaks the written FD-23 contract; no identity code is marked as a file format

- **Severity:** medium
- **Category:** slop (drifted duplicate of a persisted rule)
- **Frequency:** per model import; persisted in sidecars and scenes
- **Rule:** 1, 3, 4
- **Sources:** ASSET-3; DATA confirmed the contract scope
- **Evidence:** `RenderingContentDesign.md:507` (format-neutral contract: escape `/`, `#`, `\`; unnamed `(unnamed)`; repeats `Name#2`); `AssetSystem.md:147` ("Parts: follow FD-23", now stale, rule 3); `FbxMesh.cpp:68-112` follows it (`EscapeName` `:68-82`, `NameNodes` with `#n` repeats `:91-112`); `GltfModel.cpp:157-162` names an unnamed node `Node` plus its index in the file's global nodes array (`:161`), and the `unique` lambda (`:226-233`, used at `:251, 278`) appends `.N` and escapes nothing; the Sponza glTF has one unnamed node with an unnamed mesh, so all 103 parts are `Node0/Primitive<n>`; `ContentIndex.cpp:206-238` `DeriveAssetId` (declaration `ContentIndex.hpp:76-78`) and its prefixes (`:189, 281, 312, 599, 608`) carry no format mark, rely on `ECS::Detail::HashText`, and hand-format a UUID (`:225-237`, repeating `AssetId.cpp:28-29` and `:58-71`) only to parse it back; tracked `Sponza.ravenscene` (all 103 part IDs) and `Materials.ravenscene` (derived part IDs from FlightHelmet, MetalRoughSpheres and ToyCar) reference the derived IDs. The model sidecars themselves are untracked (`.gitignore:30`, `/Games/*/Content/External/`).
- **Why it matters:** inserting a node anywhere before an unnamed node in the file's nodes array shifts its index, so its parts get new IDs and scene references break (FBX's `(unnamed)#n` scheme shifts only among siblings). The glTF name path is ambiguous and traversal-order dependent: a node literally named `A/B` gets a `.2` suffix rather than colliding, and a node whose name ends in `.2` can clash with the suffix scheme. An unmarked `DeriveAssetId` invites a "cleanup" that re-IDs everything. All glTF content today is the untracked Khronos test set, and DCC exports usually name every node, so the failure cases are rare and nothing is on a hot path.
- **Fix:**
  1. After CQ2-ASSET-15 (so `#` names round-trip): `ModelFile.hpp/.cpp`: one `ModelNamePath` rule used by both importers, the FD-23 contract as written (unnamed node `(unnamed)`, repeats `#n`, escape `/`, `#`, `\`), using FBX's existing `EscapeName` and `#n` code moved into `ModelFile`; bump the model importer version; mark it "file format; never change". For Sponza this gives `(unnamed)/Primitive<n>`.
  2. `ContentIndex.cpp` plus a private `Detail` helper header shared with `AssetId.cpp`: mark `DeriveAssetId` and the prefixes; build the ID from bytes through the helper (a public `AssetId::FromBytes` would edit a game-contract header and ride the rule 10 batch).
  3. Migrate the part tables: bumping the importer version invalidates only the reload cache, and `UpdatePartTable` (`ContentIndex.cpp:180-200`) keeps every old part line and reports it as Missing, while `FetchTestModels.py`'s `write_model_sidecars` (`:148-159`) writes a sidecar only when none exists, so on an existing checkout `import-model` would exit 2 for Sponza's 103 parts and `subprocess.run(check=True)` (`:220`) would raise. So the fetch script resets each Khronos model sidecar's part table before importing (or the note tells developers to delete those sidecars once). Regenerate the tracked Sponza and Materials scenes in the same commit; every developer re-runs the fetch and import locally.
  4. One tracked CPU test, `Tests/ModelIdentityTests.cpp`, pinning `DeriveAssetId`, the escaping and a `#` round trip through the sidecar reader (allowed by the minimal-test rule: step 1 rewrites exactly this behavior).
  5. Update `RenderingContentDesign.md:507` and `AssetSystem.md:147`.
- **Effort:** M
- **Timing:** now, before more glTF content is imported; after CQ2-ASSET-15
- **Overlaps:** CQ2-X-06, CQ2-ASSET-15
- **Panel discussion:** delegated: it is a technical identity format; designers see only part names in import reports and two sample scenes' labels.
- **Verification:** confirmed with corrections; severity high -> medium because no bug has been seen, nothing is on a hot path, and all glTF content is the untracked test set. Corrected: sidecars are untracked; `A/B` gets a suffix rather than colliding; the index is global; step 3 needed a migration step; `FromBytes` goes private; the name rule is FD-23's plain `(unnamed)`, not a mesh-name fallback.

#### CQ2-ASSET-04 Saving any asset file rescans the whole content tree and re-parses every model

- **Severity:** medium
- **Category:** slow (O(total) per save)
- **Frequency:** per content save in development (the full rescan and re-parse, on a reload worker); every 2 s audit re-walks the tree (a stat of every file and a read of every sidecar, on the watcher thread). Subfolder saves are noticed only by that audit, because the project's directory watch is not recursive (`ReloadService.cpp:278`).
- **Rule:** 3 (for `RenderingContentDesign.md:509`)
- **Sources:** ASSET-4 (step 4 merged into CQ2-DATA-06)
- **Evidence:** `SceneProject.cpp:32-41` (the project watch's input is the project text plus `ContentFingerprint(root)`); `ContentIndex.cpp:524-541` (the fingerprint walks the whole tree and includes size and time for every file with a role, `:532-533`); a change runs `DecodeDevelopment`, then `ScanContent(root, true)` (`SceneProject.cpp:205`), which calls `ImportModel` for every model sidecar (`ContentIndex.cpp:420-425`); `ImportModel` parses each glTF twice with `cgltf_load_buffers`, through `ListModelParts` (`:338`) and `ReadGltfMaterials` (`:264`), both via `GltfModel.cpp:69-84`. `RenderingContentDesign.md:509` says "The scan reads node names only (ufbx without geometry)", true for FBX (`FbxMesh.cpp:275`) and false for glTF. The most frequent trigger is a scene save: scenes are own-format files and stay in the fingerprint even after step 1 (`ContentIndex.cpp:62, 492-496`).
- **Why it matters:** the fetched content holds about 29.6 MB of glTF data (Sponza `.bin` 9.53 + `.gltf` 0.17, MetalRoughSpheres 11.22, ToyCar 5.42, FlightHelmet `.bin` 3.23 + `.gltf` 0.02), parsed twice per rescan: about 59 MB read plus about 59 MB memcpy on a reload worker per content save, competing with the asset's own reload. The 100-300 ms figure is an unexplained estimate.
- **Fix:**
  1. `ContentIndex.cpp`: model files keep size and time in the fingerprint (their part tables depend on content); textures, audio, skies and shader sources contribute only their path. Update the `SceneProject.cpp:32-33` comment and B0 contract 9 ("a new or edited sidecar or asset file republishes the project") in the same commit.
  2. `GltfModel.cpp`: node and part listing parse JSON only, without buffers or validation, with a comment that decoding still validates (so nobody "restores" validation in the listing); materials load buffers only for embedded images.
  3. Reuse `ImportModel` results for unchanged model files through a cache keyed by path, size and time (or hash) that survives across the static `SceneProject::Decode` calls, held in `SceneProject::Impl` and passed into `ScanContent`.
  4. Fix `RenderingContentDesign.md:509`.
- **Effort:** M
- **Timing:** now
- **Overlaps:** CQ2-DATA-06, CQ2-CORE-06
- **Verification:** confirmed with corrections; severity medium -> medium. Corrected: 29.6 MB parsed twice, not 59 MB twice; the full rescan runs per save, the audit only re-walks; rule 8 dropped; scene saves are the most frequent trigger; step 1 updates the B0 contract text; step 3 names where its cache lives.

#### CQ2-ASSET-05 Every published reload re-reads and byte-hashes its whole file on the main thread, a check the worker already did

- **Severity:** medium
- **Category:** slow (redundant main-thread I/O)
- **Frequency:** per reload publish (per part for models)
- **Rule:** 8
- **Sources:** ASSET-5; CORE's challenge (fix reduced to deletion)
- **Evidence:** `AssetStore.cpp:131-135, 517`; the reload worker re-reads after import and discards a superseded result (`ReloadService.cpp:434-435, 459-470`), and `Changed()` drops a ready result on a newer save (`SettledFileWatch.hpp:89-93`).
- **Why it matters:** estimate 13-15 ms per frame in Release per 11.2 MB part published (one or two parts per frame): byte-wise FNV-1a is bound by its multiply chain, about 4 cycles per byte, so 11.2 MB takes about 10 ms plus an OS-cache read of a few ms. The large cost lands on `.glb` files and large textures; for `.gltf` models `IsCurrent` hashes only the JSON file (Sponza: 167 KB per part), not the `.bin`. It does not explain the recorded 33-35 ms Debug reload frames, which involved small files. Development only, one hitch frame per publish.
- **Fix:** `AssetStore.cpp`: delete the `IsCurrent` call from `ApplyReloads` (one line). A save landing between the worker's check and the next watcher pass would publish a stale result for a moment, but the new watch's baseline is the decoded bytes (`AssetStore.cpp:327-333`, `SettledFileWatch.hpp:43-46`), so the next pass re-imports; the same race exists today for a save after `IsCurrent` returns. A metadata-only test is not safe on the laptop's exFAT drive. `ManagedAsset::IsCurrent` stays in use through `AssetCatalogUpdate::IsCurrent` (`AssetStore.cpp:369-375`, `SceneSession.cpp:101`; CQ2-DATA-06).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-CORE-06
- **Verification:** confirmed; severity medium -> medium as a reload-loop hitch (low would also be defensible). Added: the cost falls on `.glb` and large textures, not `.gltf` parts.

#### CQ2-ASSET-06 Adding an asset kind still touches seven sites in `AssetStore.cpp` and `ManagedAsset.hpp`, two of them silent defaults; decoding dispatches on its own extension list and the importer version is a nested ternary

- **Severity:** medium
- **Category:** slop (duplicate kind facts)
- **Frequency:** n/a (per new file-backed kind; none is scheduled in M8)
- **Rule:** 1, 11
- **Sources:** ASSET-6
- **Evidence:** in `AssetStore.cpp`: `:101-117` (extension dispatch repeating `AssetKinds.hpp:57-70`; it throws on an unknown extension at `:117`, so this drift is loud), `:150-154` (`Commit` hand-swaps per-kind members), `:285-315` (`Load` dispatches on kind), `:319-324` (a hard-coded watch-eligibility list: a new kind missing from it is silently never watched), `:326-329` (a nested importer ternary: glTF uses `ImporterVersion::Fbx`, JPEG `::Png`, and any unlisted kind silently falls through to `::Png`), `:523-525` (result flags), `:233-241` (`RecordOf` builds a temporary `AssetCatalog` for each `Publish`, `LoadNow` and `ApplyReloads`, `:253, 272, 516`); in `ManagedAsset.hpp`: the `DecodedAsset` variant (`:28`) and the per-kind `shared_ptr` members (`:46-53`). No uniqueness check in `AssetKinds.hpp:55-70`, so `RoleOf` (`ContentIndex.cpp:56-63`) and `FindAssetKindByKeyword` resolve duplicates by iteration order (rule 11). The importer names are documented (`ImporterVersions.hpp:11, 15`), so their rename is polish.
- **Why it matters:** the two silent fall-through defaults (the ternary's final `::Png` and the watch list) are what rule 1 forbids, more than the edit count; a new kind would be mis-versioned or never watched without any error.
- **Fix:**
  1. `AssetKinds.hpp`: an importer-version column and a watch-eligibility column, and a constexpr uniqueness check over extensions, keywords and tags only (not `DisplayName`: Model and Mesh both show "model", `:58, 60`).
  2. `AssetStore.cpp`: `Load(record, colorSpace, decoded)` instead of `(catalog, id)` (`AssetRecord`, `AssetRecord.hpp:41-50`, has no color space; today `Load` reads it from `catalog.GetTexture({ id }).ColorSpace`, `:292`); `Acquire` (`:399`) and `PrepareCatalog` (`:487`, which already computes it at `:484`) pass it; delete `RecordOf`.
  3. Its own small step: rename the importer versions to `Model` and `Image` in `ImporterVersions.hpp` and its doc references (`HotReloadDesign.md:136, 230`).
  4. With the next file-backed kind: `DecodeAsset(kind, ...)` with a throwing default; one `AssetContents` struct swapped whole.
- **Effort:** M
- **Timing:** steps 1-3 now; step 4 with the next file-backed kind
- **Overlaps:** CQ-DATA-01
- **Verification:** confirmed with corrections; severity medium -> medium because the silent fall-through defaults break rule 1. Corrected: two of the seven sites are in `ManagedAsset.hpp`; Font is not scheduled; step 2 as written would not compile (color space); the uniqueness check excludes display names; the rename is its own step.

#### CQ2-ASSET-07 The two model importers drifted: two welders, different triangle and file limits, three glTF checks, and material ranges copied from MaterialFile

- **Severity:** medium
- **Category:** slop (drifted duplicates)
- **Frequency:** per model decode
- **Rule:** 1, 6
- **Sources:** ASSET-7; CQ-DATA-06, CQ-DATA-09
- **Evidence:** `GltfModel.cpp:420-451` (hand weld, byte-by-byte FNV over the 60-byte `ColorVertex`, which has no padding, `ColorVertex.hpp:22`) vs `FbxMesh.cpp:212-225` (`ufbx_generate_indices`; `:224` copies `indices` with `assign` where a move would do); triangle limits `FbxMesh.cpp:24` 262,144 vs `GltfModel.cpp:29` 16M; file limits: the main `.fbx`, `.gltf` or `.glb` file is capped at 64 MiB for both formats (`ModelFile.cpp:24` via `FbxMesh.cpp:22` in the scan; `AssetStore.cpp:37`, one limit for every kind, at run time), so a `.glb` with embedded buffers over 64 MiB fails today, while each external `.bin` buffer loaded through the cgltf callback gets 1 GiB (`GltfModel.cpp:28, 41`); FBX also has a 128 MiB parser memory cap (`FbxMesh.cpp:23`, applied at `:55-56, 218`). The comment at `ModelFile.cpp:23` ("The same limit for every format") is accurate for the main file; its omission is that external glTF buffers bypass it. The glTF extension check is written four times (`ModelFile.cpp:14-18`, `ContentIndex.cpp:349, 596`, `AssetStore.cpp:102`); material clamps `GltfModel.cpp:576, 587-607` copy `MaterialFile.cpp:23, 121-137`.
- **Why it matters:** designer-visible: a 300k-triangle model loads as `.gltf` and fails as `.fbx`. With no content cook (O5), players decode `.fbx` and `.glb` at load too, so the limits also bound shipped games. See the owner question in section 11.
- **Fix:**
  1. `ModelFile.hpp`: `MaxModelTriangles` and `MaxModelFileBytes` with reasons, used by both importers (values per the owner's answer; raising the main-file limit also needs a per-kind read limit in `AssetStore.cpp:37` and, for FBX, a matching `MaxParserBytes`).
  2. One Raven-owned `WeldTriangles` with a word-wise hash, used by both importers and replacing `ufbx_generate_indices` (the glTF path cannot call ufbx, which is reached only from `FbxMesh.cpp`, its seam). This changes FBX weld behavior, so check the sample FBX models (vertex and index counts, a capture).
  3. Public `IsGltfModel(path)` used at all four sites.
  4. Import `MaterialFile`'s named ranges as exported named constants in `MaterialFile.hpp` (moved here from CQ2-RLOOK-18); keep the 1,000 cd/m2 emissive mapping in `GltfModel.cpp` as a named constant.
- **Effort:** S
- **Timing:** steps 2-4 now (in CQ2-ASSET-01's series); step 1 after the owner's answer
- **Overlaps:** CQ-DATA-06, CQ-DATA-09, CQ2-X-06, CQ2-RLOOK-18
- **Verification:** confirmed with corrections; severity medium -> medium because the triangle-limit difference is designer-visible and needs the owner. Corrected: both formats' main files are capped at 64 MiB (only external buffers get 1 GiB); added the FBX parser cap and a fourth extension check; the shared welder must be Raven-owned; the owner question's option (a) and its cost line were corrected.

#### CQ2-ASSET-08 `ContentIndex.cpp` does six jobs in 622 lines; `ScanContent` is 158 lines with a 76-line branch nested five deep that hides a duplicate-ID repair bug

- **Severity:** medium
- **Category:** readability (long function, file with several jobs) hiding a latent defect
- **Frequency:** n/a (per content scan for the defect)
- **Rule:** 7, 3
- **Sources:** ASSET-8
- **Evidence:** `ContentIndex.cpp:86-170` (sidecar parse and format), `172-238` (`UpdatePartTable` and `DeriveAssetId`, grouped as one job by judgment), `240-322` (glTF material import), `324-352` (`ImportModel`), `361-551` (`ScanContent` and `ContentFingerprint`), `554-621` (`RenamePart`, `ReadModel`); `ScanContent :361-518`, branch `:401-476` (76 lines; for, try, if role, if createSidecars, try); `ParseSidecar(Files::ReadBinary(x, MaxSidecarBytes), x)` repeated six times (`:286, 334, 410, 466, 559, 587`). Latent defect: when an own-format file (`.ravenmaterial`, `.ravensound` or `.ravenscene`, claimed with `Sidecar=false` at `:506`) already owns an ID that a later sidecar repeats, `ownerTime` is set to `file_time_type::max()` (`:446`), so `thisTime > ownerTime` is never true and the code reaches `:466` and runs `ParseSidecar` on the own-format file; that throws "expected raven-asset 1" (or a size error for a scene over 64 KiB), the catch at `:510` records the misleading text as the problem, and the duplicate is never repaired. The comment at `:441-443` describes only the sidecar-versus-sidecar case.
- **Fix (in CQ2-ASSET-03/04's series):**
  1. `ReadSidecar(path)` helper.
  2. Extract `ClaimSidecar` and `RepairDuplicateId`, and fix the own-format owner case in the same step: when the owner is not a sidecar, always rename this sidecar's ID (pure extraction would carry the bug over). Fix the `:441-443` comment.
  3. Optional, after steps 1-2 and only if CQ2-ASSET-03/04 grow the file: split into `Sidecar.cpp`, `ContentScan.cpp`, `ModelImport.cpp` behind the one header, one move per commit (AGENTS.md warns against excessive file splitting, and 622 lines is moderate).
- **Effort:** M
- **Timing:** with CQ2-ASSET-03 and CQ2-ASSET-04
- **Overlaps:** CQ2-X-02, CQ2-ASSET-15
- **Verification:** confirmed with corrections; severity medium -> medium, strengthened by the latent duplicate-ID defect the long branch hides. Corrected: 76-line branch; step 2 fixes the defect; step 3 made optional.

#### CQ2-ASSET-09 New asset and UI code carries stale texts, and the public `Style::Font` and `Weight` describe behavior nothing implements

- **Severity:** medium
- **Category:** slop (stale comments and error text; silent no-op on a public field)
- **Frequency:** n/a
- **Rule:** 3
- **Sources:** ASSET-9; CQ-MEDIA-01
- **Evidence:** `ContentIndex.cpp:29` (the comment says `MaxHeaderBytes` (64) is "Enough for ... any sound event", but sound events use `MaxSoundEventBytes`, 1 MiB, `:31`), `:124` (the error says "expected kind texture, mesh or audio" while the check accepts every file-backed kind without an ID header, shader and sky included); `ContentIndex.hpp:18-19` (lists only PNG, FBX, audio, `.ravenscene` and `.ravensound`), `:25` (`kind texture|mesh|audio`); `Model.hpp:43-44` ("an FBX beside its sidecar", while `ReadModel` handles glTF, `ContentIndex.cpp:595-608`); `ModelFile.cpp:23` (partly misleading, CQ2-ASSET-07); `Ui.hpp:93-96` documents `AssetRef<FontAsset> Font` and a CSS `Weight` with no reader anywhere (Private/UI has no "Font" or "Weight" token, `TextStyle` in `TextSystem.hpp:33-44` has neither, and `FontAsset` appears only in `AssetRef.hpp` and `AssetKinds.hpp`); docs `RenderingContentDesign.md:509` (stale for glTF) and `AssetSystem.md:50` (the "Windows Perspective sample loads `Content/Meshes/Cube.fbx` ... through `AssetResources::LoadMesh`; run with `--perspective`": the folder, the option and the service are gone).
- **Why it matters:** a game programmer setting `Weight = 700` through the immediate API gets regular text with no log line, in a public header game developers copy (rule 3).
- **Fix:**
  1. `ContentIndex.cpp/.hpp`: build the kind list in the error from the table; fix the comments.
  2. `UiContext.cpp`: log once when a non-default font or weight is set (one comparison per element per frame and one flag; no per-element string building, rule 8).
  3. Next contract batch: `Ui.hpp` marks Font and Weight "reserved" and lands the `Edges` rename; fix the comment at `Model.hpp:43-44`.
  4. Docs with CQ2-ASSET-02 and -04.
- **Effort:** S
- **Timing:** steps 1-2 now; step 3 in the next contract batch
- **Overlaps:** CQ-MEDIA-01, CQ2-X-03
- **Verification:** confirmed with corrections; severity medium -> medium because a public header developers copy documents behavior nothing implements. Corrected: `AssetSystem.md:50`, not `:46`; `VisualQualityDesign.md:211` dropped (true for runtime loads); "game programmer", not "designer"; `Model.hpp:43-44`.

#### CQ2-ASSET-10 `ApplyReloads` walks every cached asset and repeats the renderer's slot collection every frame

- **Severity:** low
- **Category:** slow (O(total) where O(changed) is possible)
- **Frequency:** per frame
- **Rule:** 8
- **Sources:** ASSET-10; RRES confirmed the drop is safe; CQ-VK-11
- **Evidence:** `AssetStore.cpp:505-512, 538-542`; the renderer already collects in `CreateTextureSlot`, per drawn frame and `ReleaseTexture` (`VulkanContext.cpp:895, 931, 1148`).
- **Fix:**
  1. `AssetStore.cpp:541`: delete the renderer call (keep the expired-entry sweep).
  2. With CQ2-ASSET-01 step 5: a ready list fed by watch notifications; sweep only after releases.
- **Effort:** S
- **Timing:** step 1 now; step 2 with CQ2-ASSET-01
- **Overlaps:** CQ-VK-11

#### CQ2-ASSET-11 Misnamed image-source files and dead declarations

- **Severity:** low
- **Category:** slop (dead code, misleading name)
- **Frequency:** n/a
- **Rule:** none
- **Sources:** ASSET-11; CQ-DATA-08, CQ-MEDIA-06
- **Evidence:** `PngFileWatch.hpp:11`, `PngFileWatch.cpp:91-100` (no watch; also decodes JPEG); `ImageSource.hpp:10` `ReadEncoded` (only dead callers); public `Images::Load` (`Image.hpp:12-31`); `UiContext.hpp:121-122` flags never used; text/UI dead members (`TextSystem.hpp:95-103`, `UiContext.hpp:43, 56`, `Entry::Interactive`); `TextSystem::Prepare` (no caller; its trial deadline passed).
- **Fix:**
  1. Move `DecodePngSource` into `Image.cpp` as `DecodeTextureImage`; delete `PngFileWatch.*`.
  2. Delete the UI and text dead members and `TextSystem::Prepare` (private files).
  3. Next contract batch: delete `Images::Load` and its docs.
- **Effort:** S
- **Timing:** steps 1-2 now; step 3 in the next contract batch
- **Overlaps:** CQ-DATA-08, CQ-MEDIA-06, CQ-MEDIA-02

#### CQ2-ASSET-12 The new `UiText` path builds three strings per element per frame

- **Severity:** low
- **Category:** slow (hot-path allocation)
- **Frequency:** per `UiText` element per frame (no game uses it yet)
- **Rule:** 8
- **Sources:** ASSET-12; CQ-MEDIA-02
- **Evidence:** `UiContext.cpp:189-213, 215-218, 378-381, 173`.
- **Fix:** `Localize` returns the key unchanged without scanning when it has no `{`; `Shown` and `Add` take `std::string&&`.
- **Effort:** S
- **Timing:** with CQ-MEDIA-02 step 3
- **Overlaps:** CQ-MEDIA-02

#### CQ2-ASSET-13 External glTF buffers (`.bin`) are not reload inputs, so a `.bin`-only edit does not reload its model (a documented development limit)

- **Severity:** low
- **Category:** missing feature (development reload coverage)
- **Frequency:** per edit of a glTF's external buffer, in development
- **Rule:** none (`docs/AssetSystem.md:150` describes the behavior correctly)
- **Sources:** ASSET-13 (new in round 2, from CORE's question)
- **Evidence:** `SettledFileWatch.hpp:47` (one input); `AssetStore.cpp:323-334` (the watch reads only `result->Source`; meshes are watched in development, `GameSession.cpp:79`); `GltfModel.cpp:36-55, 69-84` (buffers read through the callback and never reported); `Sponza.gltf` and `FlightHelmet.gltf` reference external `.bin` files (downloaded, git-ignored content). Already documented: `docs/AssetSystem.md:150`, added with glTF in `f5c5be4` (2026-11-30): "Edits to a `.gltf`'s external `.bin` are not watched; save the `.gltf` too, or use `.glb`." Not relevant to the claim: `.bin` is in no `AssetKinds` row (the mesh row is `AssetKinds.hpp:60`), so `ContentFingerprint` skips it (`ContentIndex.cpp:528-531`), but the fingerprint only republishes the project (`SceneProject.cpp:33-41`) and would not reload meshes even if it listed `.bin`.
- **Why it matters:** a re-export that changes only vertex data leaves the `.gltf` identical, so nothing reloads until the `.gltf` is saved or the app restarts. Development-only, documented, with a workaround, and only downloaded test content is affected today.
- **Fix:**
  1. `GltfModel.cpp`, `ModelFile.hpp/.cpp`: record the buffer paths opened through the read callback and return them.
  2. After CQ2-RRES-06 step 1 has landed (alone the change would touch SettledFileWatch, AssetStore, ManagedAsset, GltfModel and ModelFile, more than one snippet): reuse its `Inputs` plumbing so the watch follows the buffers, or attach them to CQ2-ASSET-01's shared per-file watch. Once the `.bin` is a reload input, the reload service hashes it and `cgltf_load_buffers` reads it again from disk, doubling the I/O and letting the decoded bytes differ from the hashed snapshot: either feed the decode from the snapshot or state the double read.
  3. Same commit: update `docs/AssetSystem.md:150` (rule 3).
  4. Hand check: edit `Sponza.bin` in Debug and see the parts reload.
- **Effort:** S (after CQ2-RRES-06 step 1)
- **Timing:** rides with the `Inputs` plumbing whenever it lands; not a V7 entry condition
- **Overlaps:** CQ2-CORE-06, CQ2-RRES-06, CQ2-ASSET-01
- **Verification:** overstated; severity medium -> low because the gap is development-only, already documented with a workaround (`AssetSystem.md:150`) and affects only downloaded test content. Corrected: rule 3 and the "slop" category withdrawn; the fingerprint evidence is beside the point; step 2 must handle the double read; a doc step added.

#### CQ2-ASSET-14 The sky decoder bounds encoded size and dimensions but not its working set; a full copy of the luminance array is kept only to find the median with `nth_element`

- **Severity:** low
- **Category:** slow (memory)
- **Frequency:** per sky image load or reload
- **Rule:** 6
- **Sources:** ASSET-14 (new in round 2; covers the malformed-input blind spot)
- **Evidence:** `Image.cpp:150-178`, `:196` (copies the luminance array), `:197` (`std::nth_element` on the copy), `:199, 201, 214-215`. Malformed-file recovery for skies and glTF otherwise follows FD-06 (named errors, last-good contents, scan problems collected).
- **Why it matters:** derived 28 bytes per texel: a legal 16384x8192 `.hdr` peaks near 3.8 GB.
- **Fix:**
  1. `Image.cpp`: `nth_element` in place on the luminance array and drop the copy; name the 64x sun clamp; `std::numbers::pi`. No designer-visible change.
  2. With V10's lighting guide: decide whether to lower the accepted width (designer-visible; raise it then).
- **Effort:** S
- **Timing:** step 1 later; step 2 with V10
- **Overlaps:** CQ2-RLOOK-18

#### CQ2-ASSET-15 Model sidecars cut each line at the first `#`, even inside quoted part names, so FD-23 repeat names (`Name#2`) and escaped `#` are written but cannot be read back, and the model drops out of the content index

- **Severity:** high
- **Category:** slop (drifted duplicate of a persisted-format reader) that loses data
- **Frequency:** per content scan and model import; persisted in every model sidecar
- **Rule:** 1, 4
- **Sources:** completeness critic (CRIT-1)
- **Evidence:** `ContentIndex.cpp:96-97` (`ParseSidecar` cuts the line at `line.find('#')` before tokenizing, with no quote handling); `:136` (part lines are read as `std::quoted(part.Path) >> value`, so `part "Axle/Wheel#2" <uuid>` becomes the unterminated token `"Axle/Wheel`, no UUID is left, and the line fails); `:161-168` (`FormatSidecar` writes the path through `std::quoted`, keeping `#`; an escaped `\#` is written as `\\#` and breaks the same way); `FbxMesh.cpp:68-80` (`EscapeName` writes `#` in node names as `\#`) and `:91-103` (repeated sibling names become `Name#2`, the FD-23 contract, `RenderingContentDesign.md:507`); `ListFbxParts` (`:273-279`) feeds them into `UpdatePartTable` and the sidecar. glTF escapes nothing (`GltfModel.cpp:226-233`), so a glTF node whose own name contains `#` triggers it today. `SceneProject.cpp:49-65` already has a quote-aware `StripComment` for the same line format; ContentIndex does not use it. Every reader site fails the same way: the scan (`:410`; the throw is caught at `:510`, recorded as a Problem, and the whole sidecar, model and parts with it, is skipped), `ImportModel` (`:334`), rename-part (`:559, 587`), the other reads at `:286` and `:466`, and `ProjectUpgrade.cpp:108`. `git grep ParseSidecar -- Tests` finds nothing; the only tracked sidecar with parts, `Games/Samples/Content/Meshes/Cart.fbx.ravenasset`, has no `#`, so the bug is latent for tracked content.
- **Why it matters:** failure scenario: an FBX with two sibling nodes named `Wheel` (common in DCC exports). The first scan or import writes `part "Axle/Wheel#2" <uuid>`; every later read fails with "expected part ...", the model and all its parts drop out of the index, and scenes that reference them get placeholders until someone hand-edits the sidecar. CQ2-ASSET-03 step 1 moves glTF onto the same `#` repeat rule, which would put `#` into every repeated glTF name, the Khronos and Sponza sidecars included, so this must land first.
- **Fix:**
  1. Move SceneProject's quote-aware `StripComment` into one shared private place, `Core/TextFormat.hpp/.cpp` (it also serves CQ2-DATA-10), and use it in `ContentIndex.cpp`'s `ParseSidecar` (two files plus the new pair). If CQ2-DATA-10 is not taken up, a smaller step: make `StripComment` non-static in an existing private header and call it from `ContentIndex.cpp`.
  2. Add a `part "A/B#2"` and an escaped `\#` round-trip case to the `Tests/ModelIdentityTests.cpp` that CQ2-ASSET-03 step 4 creates (allowed under the minimal-test rule, because CQ2-ASSET-03 rewrites exactly this behavior).
  3. Land steps 1-2 before CQ2-ASSET-03 step 1.
- **Effort:** S
- **Timing:** now, before CQ2-ASSET-03 step 1
- **Overlaps:** CQ2-ASSET-03, CQ2-DATA-02, CQ2-DATA-10, CQ2-ASSET-08
- **Verification:** confirmed (completeness critic, verified separately); severity high -> high because a legal FD-23 name makes a whole model and its parts silently drop out of the index, and the next scheduled fix (CQ2-ASSET-03) would trigger it on every repeated glTF name. Added: glTF names containing `#` trigger it today; an escaped `#` is written as `\\#`.

### 7.7 GP: physics, input and audio

#### CQ2-GP-01 Raven's Jolt-facing code runs 4-15 times slower in Debug (movers) and 7-11 times (picking) while Jolt itself is optimized there

- **Severity:** low
- **Category:** slow (iteration speed in Debug)
- **Frequency:** Debug builds: per mover per fixed step, per pick
- **Rule:** none
- **Sources:** GP-1 (revised in round 2 after BLD's analysis)
- **Evidence:** `GameServicesDesign.md:531-535` (movers 0.52/7.7/45.3 ms Debug vs 0.12/0.70/3.1 ms Release at 10/100/500 movers: 4.3x, 11x and 14.6x); `:474-480` (picking 7-11 times slower); `:430-431` (rigid bodies only 3.4 times at 1,000 bodies, Jolt optimized via `cmake/RavenJolt.cmake:60-64`).
- **Why it matters:** at 100 movers a Debug fixed step costs 7.7 ms (measured), half a 60 Hz frame, in the build where hot reload is exercised.
- **Fix:**
  1. Profile `PhysicsBenchmark` at 100 movers and the 50k pick in x64-debug; record the share of `CharacterMovers.cpp` and `PickWorld.cpp` self time.
  2. Only if large: a design note with BLD for a directory-scoped OBJECT library (the Jolt/text pattern), option default OFF, excluded from auto-discovery. A per-file `/O2` cannot work: RavenCore's Debug flags carry `/RTC1` and `/ZI`, both rejected with `/O2` and not removable per file at the CMake 3.28 floor, and `_ITERATOR_DEBUG_LEVEL` must match across the target.
- **Effort:** S (measure); M if step 2 is taken
- **Timing:** measure now; step 2 only on the measurement
- **Overlaps:** none
- **Panel discussion:** GP withdrew the per-file switch; BLD and GP agree that losing Edit and Continue in the code most likely to be debugged must not be the default.

#### CQ2-GP-02 `CharacterMovers`' rebuild rule: the comment mislabels game-written capsule settings as engine-written fields, and the rebuild-versus-reshape split is kept in two field lists

- **Severity:** medium
- **Category:** readability (misleading comment over correct code; split rule)
- **Frequency:** n/a (per new character setting)
- **Rule:** 3, 1, 6
- **Sources:** GP-2; CQ-GP-06 (gravity), CQ-GP-12
- **Evidence:** `CharacterMovers.cpp:65` says "The fields the engine writes; differences in the others are game edits", while the function at `:66-70` compares `Radius`, `HalfHeight`, `MaxSlope`, `Layer` and `Backend`, all game-written settings; the engine writes exactly the three fields it leaves out, `Velocity`, `Ground` and `GroundNormal` (`PhysicsComponents.hpp:96-99, 117-119`, written at `CharacterMovers.cpp:587-594`). The second list is in `Apply`: `SameSettings` is called at `:403` and the shape-only test (`Layer`, `MaxSlope`, `Backend`) sits at `:405-406`, about 340 lines away; if a rebuild-requiring field is missing from `SameSettings`, `Apply` just assigns `entry.Mover = mover` (`:440`) and the change takes effect only at the next unrelated rebuild. `m_Characters` is the grid (`CharacterMovers.hpp:98-99`) while `CharacterGrid` has its own vector `m_Characters` (`:84-89`). Gravity: `CharacterMovers.cpp:30` and `:531` repeat `PhysicsWorld.cpp:345`'s `SetGravity(JPH::Vec3(0, 0, -9.81f))`; unnamed 0.4 m, 0.1 m/s, -0.5 m (`:535, 548, 560`). The comment and both lists date from `aa0cc377` (2026-11-25), before the rules: old code not yet brought into line. Gravity and the named constants restate open items CQ-GP-06 step 2 and CQ-GP-12 step 1 (carried over); only the misleading comment and the split field list are new.
- **Why it matters:** a contributor following the comment would add an engine-written field; a missed setting takes effect only after an unrelated rebuild (the CQ-GP-01 failure shape, against FD-32's components-as-truth rule). Only one `MoverBackend` exists (`PhysicsComponents.hpp:78-82`) and no bug has occurred.
- **Fix (one snippet, `CharacterMovers.hpp/.cpp`, private and not a contract input):**
  1. One `Classify(now, built)` returning None/Shape/Character with a correct comment; a `Backend` change keeps forcing a full rebuild, not a reshape (state it, since with one backend the case is easy to collapse by mistake).
  2. Rename `m_Characters` to `m_Grid`.
  3. Named constants (`StairStepUp`, `GroundApproachSpeed`, `StickToFloorDepth`; rule 6); gravity from `m_System.GetGravity() * mover.GravityScale`, which is bit-identical (negation is exact), so determinism level 1 needs no re-check.
- **Effort:** S
- **Timing:** now (physics series S3)
- **Overlaps:** CQ-GP-06, CQ-GP-12, CQ-GP-01
- **Verification:** confirmed with corrections; severity medium -> medium as real but contained (no bug, one backend). Corrected: the comment mislabels rather than "says the opposite" (the code is correct); the gravity duplicate's source cited; rule 6 added; the gravity and constants steps are carried-over CQ-GP items; the code predates the rules.

#### CQ2-GP-03 The `noexcept` rule for third-party callbacks is applied unevenly

- **Severity:** low
- **Category:** slop (callback contract)
- **Frequency:** per Jolt job, per contact, per audio callback
- **Rule:** 9, 3
- **Sources:** GP-3 (path corrected in round 2)
- **Evidence:** `JoltJobs.hpp:7-11` claims every path a Jolt frame reaches is `noexcept`; `JoltJobs.cpp:21-69` overrides are not; `Private/Audio/Backends/MiniaudioDevice.cpp:96, 104`; `noexcept` listeners that `push_back` (`PhysicsWorld.cpp:218-268`); `RemoveAll` temporaries (`PhysicsWorld.cpp:378-388`, `PickWorld.cpp:119-124`); `CharacterMovers::Destroy` reaching a `push_back` (`CharacterMovers.cpp:359-364`); wording only: `MeshTangents.cpp`'s MikkTSpace callbacks are not marked `noexcept` but cannot throw (completeness critic).
- **Fix:**
  1. After CQ2-CORE-05 step 1: mark the five JoltJobs overrides `noexcept`.
  2. `MiniaudioDevice.cpp`: mark `Render` and `Notify` `noexcept`.
  3. `RemoveAll` without temporaries (with physics series S5 for PickWorld).
  4. The rule 9 clarification in section 9.
- **Effort:** S
- **Timing:** now (after CQ2-CORE-05 step 1)
- **Overlaps:** CQ2-CORE-05, CQ2-X-05

#### CQ2-GP-04 `AudioPlayer` outlived its logic: ten forwarders, a friend declaration in a public header, an exception used to check a lease, and an update that runs only on drawn frames

- **Severity:** low
- **Category:** slop (wrapper; exception as control flow)
- **Frequency:** per `PlaySound` call; per frame
- **Rule:** 1
- **Sources:** GP-4 (step 3 reworded after CORE's challenge); CQ-CORE-11 step 2, CQ-CORE-16
- **Evidence:** `AudioPlayer.cpp:54-102` (ten one-line forwarders: Stop, StopAll, IsPlaying, SetVolume, SetPitch, SetPosition, SetBusVolume, GetBusVolume, SetListener, ClearListener), `:39-52` (throw and catch per call, no once-guard), `:104-110` (`Update`, with the private clock); `AssetStore.hpp:55` `friend class AudioPlayer` (the only user is `AudioPlayer.cpp:43-45`); `GameSession.cpp:545` (called from `Render` only).
- **Fix:**
  1. `AudioPlayer.cpp`: `Play` checks the clip and returns empty without throwing (with CQ2-CORE-02 step 1).
  2. `Application.cpp`, `GameSession.hpp/.cpp`: call audio update once per loop iteration, drawn or not, with a wall-clock delta (keep the private clock or use `FrameClock`'s elapsed time, never `DeltaSeconds`, which is the fixed step in the determinism check and zero after a reset).
  3. Next contract batch: `AssetLease::GetClip()` beside `GetSky`; delete the friend.
- **Effort:** S
- **Timing:** steps 1-2 now; step 3 in the next contract batch
- **Overlaps:** CQ-CORE-16, CQ-CORE-11, AA2-CORE-04

#### CQ2-GP-05 The Jolt world is built twice per scene start and once more at host start

- **Severity:** low
- **Category:** slow (redundant rebuild)
- **Frequency:** per scene start, restart, determinism-check restart and failed step; once at startup
- **Rule:** none
- **Sources:** GP-5; verified by GAME and DATA by reading
- **Evidence:** `Application.cpp:402, 615-618`; `PhysicsWorld.cpp:991-1000` (Clear builds a fresh Impl), `:1023-1027` (a never-bound Impl fails the binding test and is cleared again), `:339-348` (16 MiB allocator, `PhysicsSystem::Init` at 65536/65536/10240).
- **Why it matters:** estimate 1-5 ms per redundant rebuild, on scene-start frames and every determinism restart.
- **Fix:**
  1. `PhysicsWorld.cpp`: replace the unconditional `Clear()` at `:1025` with `if (m_Impl->Source) Clear();` (Source is null exactly for a never-bound Impl).
  2. Prove determinism unchanged by comparing the logged tick-2 and final hashes (`Application.cpp:245-246, 275-276`) from one run before and one after; the in-process check alone passes either way.
- **Effort:** S
- **Timing:** now (with CQ2-GP-09)
- **Overlaps:** CQ2-GP-09

#### CQ2-GP-06 The C8 and decode-bound hardening copied code: two Stop-command builders and three copies of the decode messages

- **Severity:** low
- **Category:** slop (duplicates)
- **Frequency:** n/a
- **Rule:** 1
- **Sources:** GP-6; CQ-MEDIA-10
- **Evidence:** `AudioVoices.cpp:411-415` and `:478-482`; `AudioClip.cpp:97-98, 109-110, 161-162` and `:65, 116, 171`.
- **Fix:**
  1. `AudioVoices.cpp`: one `SendStop(...) noexcept`.
  2. With C8 streaming (which rewrites both decode loops): a shared growth helper and `ThrowAudio(path, reason)`.
- **Effort:** S
- **Timing:** step 1 now; step 2 with C8 streaming
- **Overlaps:** CQ-MEDIA-10

#### CQ2-GP-07 `InputRouter::SetGame` grew to 66 lines with a triple-nested lambda search and a lookup into a half-moved vector

- **Severity:** low
- **Category:** readability (long function; unwritten invariant)
- **Frequency:** per module activation
- **Rule:** 7
- **Sources:** GP-7; CQ-GP-09
- **Evidence:** `InputRouter.cpp:150-215`, `:198-207` (nested lambdas), `:153-158` (lookup after moves, correct only because moved-from names are empty and game names cannot be).
- **Fix:** extract `FindDeveloperConflict` and `WarnDeveloperConflicts`; look up the previous contexts before any move; one private `FindAction` (CQ-GP-09).
- **Effort:** S
- **Timing:** with AA2-GP-10 or the FD-29 gamepad step
- **Overlaps:** CQ-GP-09, AA2-GP-10, AA2-GP-12

#### CQ2-GP-08 Includes left behind when M6B removed the code that needed them

- **Severity:** low
- **Category:** slop (dead includes)
- **Frequency:** compile time (`AudioPlayer.hpp` reaches much of the host through `GameSession.hpp`)
- **Rule:** 3
- **Sources:** GP-8; CQ-GP-10
- **Evidence (grep in each file finds no user):** `AudioClip.cpp:14, 16`; `AudioPlayer.hpp:3`; `InputRouter.cpp:12, 14`; `PhysicsWorld.cpp:43` (`<thread>`, no user whether or not `StepNanoseconds` stays); `PhysicsWorld.cpp:37` (`<chrono>`, used only by the dead `StepNanoseconds`, `PhysicsWorld.hpp:33`, `PhysicsWorld.cpp:1021, 1204-1205`).
- **Fix:** one snippet for the six plain dead includes (`<thread>` among them); a second deletes `StepNanoseconds` and `<chrono>`. Build Debug and Release.
- **Effort:** S
- **Timing:** now (physics series S1-S2)
- **Overlaps:** CQ-GP-10

#### CQ2-GP-09 Every `PhysicsWorld::Clear` drops the collider view's line recorder, so F10 shows nothing after any scene start, Shift+F8 restart or quick-load while its flag stays on

- **Severity:** medium
- **Category:** correctness (one setting split across two lifetimes)
- **Frequency:** every scene replacement, quick-load, scene switch or failed step after F10 has been turned on (the view is off by default, `PhysicsWorld.hpp:95`, so the first start is unaffected)
- **Rule:** none (a lifetime split: the flag lives on `PhysicsWorld`, the recorder on its rebuilt `Impl`)
- **Sources:** RGAME-12 (new in round 2, found by GAME while verifying GP-5)
- **Evidence:** `PhysicsWorld.cpp:420-424` (`Lines` is an `Impl` member under `JPH_DEBUG_RENDERER`, which is on in Debug and Release, `cmake/RavenJolt.cmake:37`), `:1213-1221` (`SetColliderView` keeps the flag in `PhysicsWorld` and creates `Lines` only when toggled on), `:991-1000` (`Clear` resets `m_Impl` and builds a fresh `Impl` with no lines without re-applying the flag), `:1229` (`DrawColliders` returns early with no recorder), `:1069-1072` (`sDrawContactManifolds = world.Lines != nullptr`, so contact-manifold lines are lost too). `Clear` runs on every replaced scene (`Application.cpp:615-618`, set by `session.Prepare` at `:571` and quick-load at `:574-577`), on a scene change inside `StepWorld` (`PhysicsWorld.cpp:1021-1025`) and on a failed step (`:1012-1016`). Grep outside `out/` and `ThirdParty/` finds `SetColliderView` called only at `Application.cpp:560`. Nothing displays the state: only `IsColliderViewEnabled` (`PhysicsWorld.hpp:65`) stays true, so the first F10 press after a rebuild logs "Collider view off" (`Application.cpp:560-561`) and it takes two presses to see colliders again.
- **Why it matters:** the FD-32 iteration set (F9 step, F10 colliders, Shift+F8 restart) breaks on its most common workflow: restart while inspecting colliders shows no colliders, and the first F10 press turns the view off.
- **Fix:** `PhysicsWorld.cpp`: at the end of `Clear()`, call `SetColliderView(m_ColliderView)`, with a comment that the setting belongs to `PhysicsWorld` and outlives rebuilt worlds, and why the order works: `Clear` destroys the old `Impl` (and with it the old `LineRecorder`, a `JPH::DebugRendererSimple`, and `JPH::DebugRenderer::sInstance`) before building the new one, so `SetColliderView`'s `!sInstance` check passes; building the new `Impl` before freeing the old one would silently skip the recorder. Fixing it inside `Clear` covers every call site. Land with CQ2-GP-05; hand check F10 then Shift+F8 in the Physics sample (outlines on visible faces show only after CQ2-RLOOK-01 lands; before that the check passes on silhouettes alone).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-GP-05, CQ2-RLOOK-01
- **Verification:** confirmed with corrections; severity medium -> medium as a real functional defect in the FD-32 iteration set, confined to a developer view. Corrected: nothing reports "on" (only the internal flag stays true); added the other `Clear` sites and the lost contact lines; rule 2 replaced by a lifetime split; the fix comment explains the ordering it relies on.

#### CQ2-GP-10 Saved key bindings use `<context>/<action>#<slot>` keys, but context names may contain `/`, so a player's rebinds of such a context are written and then dropped on every load

- **Severity:** low
- **Category:** slop (unvalidated persisted key)
- **Frequency:** per user-data load and save (startup and exit); player-visible
- **Rule:** 4, 11
- **Sources:** completeness critic (CRIT-6)
- **Evidence:** `InputBindingsFile.cpp:58` writes `changed.Context + "/" + changed.Action + "#" + slot`; `:21-31` splits at the first `/` and the last `#`; `InputRouter.cpp:35-45` (`SystemTable::InputContext`) rejects only empty, duplicate and `Engine.`-prefixed names, and `:47-65` (`SystemTable::Action`) checks only empty and duplicate names. The bindings are records in the user-data store (`UserData.cpp`; `Application.cpp:414, 468`), which outlives game versions. Splitting at the first `/` and the last `#` round-trips any action name, `/` and `#` included, and any `#` in a context name; only a `/` in a context name breaks the round trip. No game uses one today (`Samples.Play`, Arena's contexts).
- **Why it matters:** failure scenario: a game declares context `Menus/Pause`; a player rebinds `Back`, the save writes `Menus/Pause/Back#0`, and the next launch splits it into context `Menus` and action `Pause/Back`; `SetBindings` fails, a warning is logged (`:39-41`), and the rebind is lost every launch. Rebinding is FD-29's player-visible promise.
- **Fix:**
  1. `InputRouter.cpp`: reject `/` in context names at declaration, with a message naming the saved-bindings key format (one file; registration already rejects bad declarations, so no game silently breaks). Action names need no new restriction.
  2. `InputBindingsFile.cpp`: mark the key format at `:21-31` and `:58` with rule 4's "file format; never change".
- **Effort:** S
- **Timing:** now (before any game ships saved bindings)
- **Overlaps:** none
- **Verification:** confirmed with corrections (completeness critic, verified separately); severity low -> low. Corrected: only a `/` in a context name breaks the round trip (the `Move/Forward` action example was wrong); the bindings are user-data records, not a free-text file; step 1 restricts only context names.

### 7.8 BLD: platform, CMake, scripts and packaging

#### CQ2-BLD-01 C++20 module dependency scanning is on for every target, though the repository has no modules: each edited file gets an extra full preprocess and a target-wide collate before it compiles

- **Severity:** high
- **Category:** slow (build time on the edit loop)
- **Frequency:** per edited C++ file per build (one scan per dirty translation unit, one target-wide collate): every host edit build and every game rebuild
- **Rule:** none
- **Sources:** PLAT-12 (new in round 2); the lead confirmed the scan rule in `out/build/x64-debug/CMakeFiles/rules.ninja:33, 82, 129` (`-scanDependencies`)
- **Evidence:** `CMakeLists.txt:3`, `Games/Samples/CMakeLists.txt:1` and `cmake/BuildGame.cmake.in:2` (`cmake_minimum_required(VERSION 3.28)`, so policy CMP0155 is NEW) and C++23 targets turn scanning on; grep finds no `SCAN_FOR_MODULES`, `CMP0155` or `CXX_MODULES` outside `out/` and `ThirdParty/`; `git ls-files` lists no `.ixx`, `.cppm` or `.mpp`, and no tracked source contains `export module` or `import std`. Cause: commit `2ac719b` (2026-11-27, "Require CMake 3.28 everywhere") raised the floor from 3.24 to 3.28, which silently set CMP0155 to NEW; before it no game build scanned (the Courtyard child `.ninja_log` of that time has 0 `.ddi` entries). The comment at `CMakeLists.txt:1-2` ("builds Raven exactly as 3.28 does") hid the behavior change. Recorded in `out/build/x64-debug/.ninja_log`, five-file edit build ending at 3,766 ms: verify_globs, staging 127-400 ms, `.ddi` scans of 259-314 ms, then the `CXX.dd`/`CXXModules.json` collate from 722 to 1,116 ms (394 ms), first object at 1,125 ms; every RavenCore `.modmap` is rewritten, so the collate is target-wide. (Other builds: a two-file build with 195-219 ms scans and a 379 ms collate; another five-file build with 204-253 ms scans and a 410 ms collate.) The Samples child log shows 322-363 ms scans and a 147 ms collate after a PCH rebuild, a full rebuild rather than a one-file edit; the Arena child 340-421 ms scans and a 232 ms collate.
- **Why it matters:** recorded: about 0.6-0.72 s of scan plus collate wall time per host edit build, from a default nobody chose. The game-edit reload share is a derived estimate (0.35-0.5 s, from the full child rebuild log) and is unconfirmed: the 2026-11-25 C10 loop numbers (1.47-1.50 s, `GameServicesDesign.md:267, 1007-1009`) predate the floor change and include no scan, while the 2026-11-27 record with scanning (`HotReloadDesign.md:297`, `33586f8`: 1.47/1.45 s) is nearly the same, which weakly argues against a large share (that record may be the build step only or another game; the same record's live check shows 1.96 s from save to active). Whether a scan uses the PCH is unverified: the child's scan edge (`build.ninja:69-74`) passes `/Yu`, `/Fp` and `/FI` for `cmake_pch.hxx`.
- **Fix:**
  1. `cmake/RavenBuildSettings.cmake`: `set(CMAKE_CXX_SCAN_FOR_MODULES OFF)` with a one-line reason. It is included before any target in both the host (`CMakeLists.txt:7`) and the child (`cmake/RavenGame.cmake:7`) and is a declared contract input (`cmake/GameContract.cmake:11`), so it rides the pre-V7 contract batch (one host reconfigure, every game rebuilds once). Optionally say in the `cmake_minimum_required` comment that the 3.28 floor enables CMP0155 scanning, so a future floor bump does not silently turn it back on.
  2. Verify from the logs: no `.ddi` or `CXX.dd` entries, the first object starts right after staging. Record before and after game-edit loop times in `HotReloadDesign.md`, stating that only measurements made after 2026-11-27 (such as `HotReloadDesign.md:297`) included the scan, and the 2026-11-25 C10 numbers did not, so neither a regression nor a saving is claimed against the wrong baseline.
  3. If modules are ever adopted, enable scanning per target.
- **Effort:** S
- **Timing:** now (next contract batch, before V7's edit-heavy series)
- **Overlaps:** CQ2-BLD-02, CQ2-BLD-03, AA2-HR-06
- **Verification:** confirmed with corrections; severity high -> high because the cost sits on every host edit build (recorded) and on the iteration loop, with a one-line fix. Corrected: evidence numbers (0.6-0.72 s, not 0.75 s); the cause is `2ac719b`; the C10 loop numbers predate scanning, so the reload share stays an unconfirmed estimate; the PCH clause is unverified.

#### CQ2-BLD-02 Content staging byte-compares about 157 MiB on every host build, in series before every RavenCore compile

- **Severity:** medium
- **Category:** slow (redundant pass on every build)
- **Frequency:** per host build only (no-op builds included) and per snapshot build; the game-edit reload loop (BuildGame) does not run `RavenContent`
- **Rule:** none
- **Sources:** PLAT-2 (now on recorded numbers); CQ-BLD-07
- **Evidence:** `cmake/RavenContent.cmake:157-162` globs `Games/*/Content/*` with `CONFIGURE_DEPENDS`, including the git-ignored External folder (114 MiB in 237 of the 405 staged files, about 72% of the bytes compared); `:164-175` add an always-run `add_custom_target(RavenContent COMMAND cmake -P StageContent-$<CONFIG>.cmake)` and `:176` makes RavenCore depend on it; `StageContent.cmake.in:6-11` (`file(COPY_FILE ... ONLY_IF_DIFFERENT)`, which compares contents); `build.ninja:90` (RavenCore objects order-only after it). The staged sources total about 157 MiB (`Games/*/Content` 141.2 MiB in 354 files, ICU data and fonts 16.0 MiB). Recorded `RavenContent` durations: Debug 275, 283, 246, 274, 273 and 241 ms; Release 576 and 612 ms. Critical-path proof from `out/build/x64-debug/.ninja_log`: staging runs 127-368 ms and the first RavenCore scans start at 369 and 377 ms, so all of it is wall time. `RavenSnapshot.py:10, 16-17` copies External into every snapshot.
- **Why it matters:** recorded cost in front of every engine edit build, growing with each test asset: about 0.24-0.28 s in Debug, roughly 6% of the 3.8 s recorded edit build, and 0.6 s in Release. Real, recorded and cheap to fix, but host builds are not the reload loop.
- **Fix:**
  1. `RavenContent.cmake`: one copy rule per staged file (`OUTPUT` the staged path, `DEPENDS` the source, `copy_if_different`; ninja still restores missing outputs, and CMake's custom-command rules use restat); delete `StageContent.cmake.in` and the comment at `:164` that describes it; fix the target COMMENT at `:173` ("dependency license", singular). Same commit (rule 3): update `docs/EngineModules.md:109` (the "generic StageContent template") and `docs/RuntimeUtilities.md:59` (already stale: "all four validated shader stages", "two sample PNGs").
  2. Move the staging dependency from RavenCore to RavenEngine and the tests that read staged content (they run from `$<TARGET_FILE_DIR:RavenEngine>`, `Tests/CMakeLists.txt:68`; `RavenPlayerInputs` already depends on RavenEngine, `RavenPlayer.cmake:13`), so C++ no longer waits for shaders and staging. Nothing compiled into RavenCore consumes staged content (`ShaderWatchConfig.hpp` comes from `file(GENERATE)`).
  3. Optional, unmeasured (a few ms at most; the whole verify_globs step is 33-50 ms per build for all globs): drop `CONFIGURE_DEPENDS` from the vendored globs (`RavenIcu.cmake:20`, `RavenYoga.cmake:14`, `RavenMsdf.cmake:27`); each update script already tells the maintainer to edit the version pin, which forces a reconfigure. This belongs with CQ2-BLD-03 step 4's `CONFIGURE_DEPENDS` work.
  4. `RavenSnapshot.py`: skip `Games/*/Content/External`. The snapshot harnesses use only Overlook, Hall and generated scenes (`Benchmark-Windows3D.py:42-45`); check that a snapshot run that never opens Sponza does not resolve its assets eagerly, since `Project.ravenproject:16` lists the Sponza scene ("needs scripts/FetchTestModels.py").
  5. Re-measure from `.ninja_log`.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-BLD-07, CQ2-BLD-01, CQ2-BLD-03, CQ2-BLD-10
- **Verification:** confirmed with corrections; severity high -> medium because a host edit build is not a goal-scale hot path (not per frame, per entity or the reload loop); the cost is recorded, contained and cheap to fix. Corrected: sizes (157 MiB staged, External 114 MiB), the Debug range (241-283 ms), the critical-path proof, the stale comment and doc lines; step 3 made optional.

#### CQ2-BLD-03 Each Debug game rebuild hashes the DLL and a now 22-24 MB PDB twice and re-runs child glob verification; the recipe grew a second copy of its changed-entries loop

- **Severity:** high (conditional: it stands only if `RAVEN_RELOAD_TRACE` shows 60 ms or more of output hashing plus verify_globs, the re-rate condition the 2026-11-26 verification set)
- **Category:** slow (redundant pass on the reload loop); duplication and readability in the recipe
- **Frequency:** per game rebuild (outputs hashed twice); per game on every host build (the recipe is an ALL custom target that depends on RavenCore, `cmake/RavenGameModule.cmake:52-57`; a no-op check hashes the outputs once and returns at `:105-106`)
- **Rule:** 1
- **Sources:** PLAT-3; CQ-BLD-02, CQ-BLD-03
- **Evidence:** `BuildGame.cmake.in:68-87` (`raven_game_output_digest` SHA-256s the manifest and every listed output), called before the build (`:89`) and after it (`:219`); in Debug `GameOutputs.txt` (`cmake/RavenGame.cmake:57-58`) lists the DLL and the linker PDB: `Samples.pdb` 22,163,456 B, `Arena.pdb` 23,711,744 B (13,946,880 B at the last assessment), `Samples.dll` 1,360,384 B, `Arena.dll` 1,492,480 B; child verify_globs 25-39 ms (latest 31 and 30 ms). `:117-137` and `:147-167` (the second added in M7, `e3b6ff2`, 2026-11-30, after the rules: rule 1) both re-read `BuildInputs.list` with `file(STRINGS)` and walk `input_entries` with `IN_LIST`; with 79-86 entries that is about 7k string comparisons, under 1 ms, so it is duplication and readability, not cost. The two passes apply different thresholds on purpose (`:130` compares against `built_at` to decide whether configure can be skipped; `:162` against `built_at` + 2 s for the coarse-timestamp clean rebuild, M7 R8; comments at `:113-116, 139-145`): not drift. `:175-196` (the body of `if(configure_needed)`) is unindented. `HotReloadDesign.md:214` deliberately left input rehashing (31-53 ms) alone; this finding targets output hashing and verify_globs only.
- **Why it matters:** derived: the prior assessment's 60-110 ms of output hashing at about 15.4 MB of DLL plus PDB, scaled by 1.64 to about 25.2 MB, gives about 98-180 ms, plus 25-39 ms of verify_globs, about 123-219 ms per Debug rebuild, or about 8-15% of the recorded 1.47-1.50 s loop (`GameServicesDesign.md:267`). Unmeasured; the recorded H5 phases (`HotReloadDesign.md:350`) include input and cache hashing, not only outputs.
- **Fix:**
  1. Measure with `RAVEN_RELOAD_TRACE=1`.
  2. `BuildGame.cmake.in`: key outputs by path, size and sub-second time; hash only on mismatch. The size-and-time key is safe only because outputs are written under `Build.lock`; say so in the snippet comment. State what verify still hashes the DLL for (a direct child build outside the lock), or record the DLL by its size-and-time key as well. This changes the stamp's third field, so the first run after it sets `repair_outputs` (`:96-100`) and does one `--clean-first` rebuild; keep writing the stamp last by rename, because the host watches `BuildInputs.sha256` (`GameModule.cpp:690-694`).
  3. Same file, its own commit and before step 4: compute the changed entries once in one pass and keep both thresholds (`built_at` for skipping configure, `built_at` + 2 s for the coarse-drive repair; one shared rule would undo M7 R8); any new path forces configure; indent.
  4. After step 3 (or a `.cpp` swap that keeps the file count leaves a stuck build): skip `CONFIGURE_DEPENDS` only in the child, through a flag the recipe passes at configure (for example `-DRAVEN_DISCOVERY_STATIC=ON`); `RavenSourceDiscovery.cmake` also serves the host's engine discovery, which keeps `CONFIGURE_DEPENDS`.
- **Effort:** S
- **Timing:** now (after CQ2-BLD-01)
- **Overlaps:** CQ-BLD-02, CQ-BLD-03, AA2-HR-06, CQ-CORE-01, CQ2-BLD-02
- **Verification:** confirmed with corrections; severity high -> high, conditional on step 1's measurement, because the derived 98-180 ms of output hashing clears the prior 60 ms re-rate bar on the reload loop. Corrected: the `IN_LIST` walk is not a cost; the two thresholds are deliberate; the derivation shown (123-219 ms); the recorded loop is 1.47-1.50 s; rule 7 dropped; step ordering and the stamp change spelled out.

#### CQ2-BLD-04 Raven3DSmoke has not compiled since 2026-11-27, and `TODO.md` and a doc still name it as a manual check

- **Severity:** medium
- **Category:** slop (dead tracked check; stale docs)
- **Frequency:** n/a (every run of `Test-Windows3D.ps1` fails at its build step)
- **Rule:** 3
- **Sources:** PLAT-1 (two breaks found by BLD); GAME and CORE answers
- **Evidence:** two independent compile errors, by reading: `Windows3DSmoke.cpp:198-201` passes an `(Entity, MaterialComponent)` lambda where `RenderWorld.hpp:32, 49-50` wants an `AssetResolver` (`2f52d1b`, 2026-11-27), and `NoUi` (`:259-271`) does not override the pure virtual `Ui::Localize` added at `Ui.hpp:134` (`d3043e3`, 2026-11-27); the smoke file was last changed at `aa0cc37` (2026-11-25). The target is `EXCLUDE_FROM_ALL` and not in CI (`RavenEngine/CMakeLists.txt:59-69`, plus `:76-78` applying warnings to it). `Test-Windows3D.ps1:29` builds it without `-DefaultLaunch`, so that path fails at its build step. Current instructions that name it: `TODO.md:23` and `InteractionGame.md:89-93`. `DevelopmentReload.md:35-36` uses `-DefaultLaunch`, which forwards to the live check (`ps1:17-21`) and is fine. `HotReloadDesign.md:24, 374`, `EngineModules.md:473-489` and `ECSDesign.md:336` are dated historical records.
- **Why it matters:** the docs point at a check that cannot run, and the CMake target pays for its own `GameSession.cpp` copy (CQ-CORE-14). Most coverage is duplicated: the live check covers a malformed scene keeping the world and a failed game build keeping active code (`Test-Windows3DLive.py:373-412`). Smoke-only checks: the DLL hash after a failed build (`ps1:79-91`, cmake -P plus `Get-FileHash`, no GPU), corrupt-DLL rejection with an unchanged generation, and a byte-exact round trip of every tracked `Levels/*.ravenscene` (`Windows3DSmoke.cpp:229-234`); `SceneFileTests.cpp:79-99` round-trips only a synthetic scene, and `Tests/HierarchyTests.cpp:114-160` only partly matches the smoke's extreme-parent-scale and destroyed-root-detach checks (`:140-190`).
- **Fix:**
  1. Keep the failed-build DLL hash check runnable without a GPU: a build-only mode of `Test-Windows3D.ps1`, or a small script CI can run (AA2-BLD-03 step 2 asked for this part in CI; moving it into the windowed GPU live check would make it manual-only). Add corrupt-DLL rejection (no new activation, then the good bytes reload once) to `Test-Windows3DLive.py`.
  2. Move the tracked-scene byte round trip (every `Levels/*.ravenscene` re-encodes to its bytes) into the live check or `SceneFileTests`, so the deletion does not silently drop it.
  3. Delete `scripts/Windows3DSmoke.cpp` and the CMake blocks (`:59-69, 76-78`); reduce `Test-Windows3D.ps1` to its `-DefaultLaunch` forwarder plus the build-only mode. This closes CQ-CORE-14.
  4. Same commit: fix `TODO.md:23` and `InteractionGame.md:89-93`; leave the dated history records as they are.
  5. Next contract batch: delete `Scene::GetAsset` (CQ2-DATA-07).
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-CORE-14, CQ2-DATA-07, CQ2-CORE-11 step 0, AA2-BLD-03
- **Panel discussion:** BLD rated high; GAME argued medium because almost nothing is lost. The lead takes medium: the harm is the misleading docs, and deletion fixes it. The puzzle-restart check is Samples game behavior and is dropped.
- **Verification:** confirmed with corrections; severity medium -> medium as misleading current docs and a dead target. Corrected: the `Sync` call lines; a second CMake block; `HierarchyTests.cpp` path; "covers the rest" overstated (the tracked-level round trip would be lost); history docs are not rewritten; the build-only hash check stays GPU-free per AA2-BLD-03.

#### CQ2-BLD-05 Vendored version pins: each settings file re-parses the header its update script parsed, though the manifest records the version; Yoga is unchecked and MikkTSpace has no pin

- **Severity:** low
- **Category:** slop (duplicates around the never-edit rule)
- **Frequency:** per configure (negligible cost); per library added
- **Rule:** 1
- **Sources:** PLAT-4; CQ-BLD-05
- **Evidence:** eight reader pairs (`RavenVma.cmake:15-19`/`UpdateVma.cmake:12-16`, cgltf, stb, ufbx, miniaudio, stb_vorbis, Jolt, and ICU, `RavenIcu.cmake:17-19` vs `UpdateIcu.cmake`; FreeType and HarfBuzz parse only in settings); manifests hold versions for 14 of 15 folders (all but MikkTSpace); `raven_vendor_manifest_version` (`VendorCopy.cmake:76-86`) used only by msdf (`RavenMsdf.cmake:19-22`), while `RavenSmaa.cmake:15` reads `MANIFEST.txt` with its own `file(STRINGS)`; `RAVEN_YOGA_VERSION` (`RavenYoga.cmake:8`) has no consumer; `UpdateMikkTSpace.cmake:22` passes no version; hand-rolled mismatch errors in four files (`RavenAudio.cmake:29-31`, `RavenVorbis.cmake:17-19`, `RavenSmaa.cmake:15-17`, `RavenJolt.cmake:16-19`); existence loops in seven update scripts (Cgltf, Icu, Jolt, MikkTSpace, Miniaudio, Smaa, StbVorbis) duplicate `raven_vendor_copy`'s own check (`VendorCopy.cmake:92-96`); the Debug `/O2` override twice (`RavenJolt.cmake:62-64`, `RavenText.cmake:21-24`). No bug resulted; a wrong Yoga copy is still caught by `CheckVendored` in CI (`windows.yml:35`).
- **Fix:**
  1. `RavenThirdParty.cmake`: `raven_vendor_pin(folder library expected)` reading the manifest version, with a comment that a manifest-based pin trusts `MANIFEST.txt` at configure time and only CI's `CheckVendored` proves the bytes match it (a hand-replaced copy is caught in CI, not at configure).
  2. Settings files, two or three per snippet: replace each reader with one call; add Yoga; give MikkTSpace a commit pin by re-running `UpdateMikkTSpace.cmake` with a new COMMIT/VERSION argument to regenerate its manifest (never hand-edit a manifest inside ThirdParty).
  3. Update scripts: drop the existence loops.
  4. A shared Debug-optimization macro for Jolt and text.
- **Effort:** M
- **Timing:** now (before the next library is vendored)
- **Overlaps:** CQ-BLD-05, AA2-BLD-02, CQ2-BLD-11
- **Verification:** confirmed with corrections; severity medium -> low because the only cost is per configure, no bug resulted and CI still catches a wrong copy. Corrected: eight reader pairs; four hand-rolled error sites; a second manifest reader in `RavenSmaa.cmake`; the unverified "ten restating comments" count dropped.

#### CQ2-BLD-06 Harness scripts: the CQ-BLD-01 duplicates remain, `live()` is 270 lines, and fixtures match exact lines of renderer shaders

- **Severity:** medium
- **Category:** readability (long function, duplicates, brittle fixtures)
- **Frequency:** per live-check or benchmark run; per shader edit that moves a fixture
- **Rule:** 1, 7
- **Sources:** PLAT-5; RLOOK's anchor answer; CQ-BLD-01
- **Evidence:** three snapshot-build copies with a hard-coded `--parallel 4` (`Benchmark-Windows3D.py:202-223` `build_snapshot`, `:226-243` `sprite_snapshot`, `Test-Windows3DLive.py:553-558`; the value is a documented convention, `Benchmark3D.md:16, 28`, `EngineModules.md:158`); `check()` twice (Live `:41-43`, Benchmark `:52-54`); percentiles twice (Live `:503-505` with no empty guard, Benchmark `:78-82` with one); PPM reading and the layer environment twice between `Compare-Captures.py` (`:49-59, 95-97`) and `Test-Windows3DLive.py` (`:159-185, 193-198`); a `runpy` import reaching the live script's internals by string key (`Benchmark-Windows3D.py:19`); `live()` at `Test-Windows3DLive.py:219-488` (270 lines); Benchmark `main()` `:364-489` (about 126 lines). Exact-line fixtures: `Color.frag.hlsl:7` (matched at Live `:268`) and the `Material.hlsli:651` color sum (`float3 color = (sun + sky + local + surface.Emissive) * RavenFrameData.Exposure.x;`, matched at Live `:309-312`; `return color;` is `:654`), plus `Color.vert.hlsl` (Live `:344, 353`), `Cull.comp.hlsl` (`:349, 355`), `GpuScene.hlsli` (`:357`) and `Stripes.hlsl` (`:449`). Every fixture fails loudly with a "fixture moved" check (`:271, 312, 345, 350, 358`), so a shader edit costs a harness edit, never a silent pass; the RavenShade and Material ones are the likely V7 targets.
- **Fix:**
  1. `RavenSnapshot.py`: `build_snapshot(...)` with a named job count; use it at the three sites. Changing the value must update `Benchmark3D.md` and `EngineModules.md` in the same commit and must not mix with recorded build-time comparisons.
  2. A shared harness module (check, percentiles with an empty guard, PPM, layer environment, diagnostic pattern) used by the live, benchmark and capture scripts; drop `runpy`.
  3. Before the first V7 `RavenShade` edit: plain comment markers `// live-check: the shaded result` after `Material.hlsli:651`'s color sum (before `return color;` at `:654`) and on `Color.frag.hlsl:7`; the harness inserts its tint after the marked line rather than replacing a line, so the marker survives V7's edits of the sum itself. No test hook goes into shipped lighting code.
  4. With V7: split `live()` per case group and Benchmark `main()` per mode; add CQ2-BLD-13's validated runs.
- **Effort:** M
- **Timing:** steps 1-3 now; step 4 with V7
- **Overlaps:** CQ-BLD-01, CQ2-BLD-13, CQ2-RLOOK-08
- **Verification:** confirmed with corrections; severity medium -> medium because `live()` is the M8 exit check edited at every V step. Corrected: the fixture line is `:651`; the PPM and layer duplicates are between the live and capture scripts; every fixture fails loudly; more fixtures listed; `--parallel 4` is a documented convention.

#### CQ2-BLD-07 The crash handler comment claims safety from a corrupt heap, but the writer allocates and prunes old reports before dumping; a crash holding the heap lock freezes the player's window for 60 s with no report

- **Severity:** low
- **Category:** readability (comment promises more than the code does)
- **Frequency:** once per crash, only when the crash holds the process heap lock (rare; player-visible)
- **Rule:** 3, 6, 9
- **Sources:** PLAT-6; confirmed by CORE
- **Evidence:** `Win32Diagnostics.cpp:19-21` and `ReleaseDesign.md:119` (claim: the writer thread protects against "no stack left ... or a corrupt heap"; only the stack problem is solved); `:107-121` (`PruneReports`: vector, paths, sort), `:123-135` (`MakeReportFolder`: `std::format`, paths), `:160-175` (`WriteReport`: pruning at `:126` runs before `WriteDump` at `:164`); `:29` (`ReportTimeoutMs`, already named), `:240` (first crash) and `:244` (second crash) wait 60 s, then `:246` terminates; `:215-226` (`ShowMessage` at `:225-226` outside the `try` at `:216-223`); unnamed numbers: 100 attempts (`:128`) and the `256 * 1024` stack (`:289`). The trigger is rare: `ReleaseDesign.md:121` already says heap corruptions that fail-fast skip every in-process handler, so only a fault inside the allocator with its lock held reaches this path; if `ShowMessage` throws, the report is already written and the writer branch (`:243-246`) ends the process.
- **Fix (one file per step):**
  1. The real fix: rewrite the comment to state what is true, and change `ReleaseDesign.md:119` in the same commit (rule 3).
  2. Optional reordering: prune at install time so a crash writes the dump first. This does not remove heap use before the dump (`MakeReportFolder`, `WriteDump`'s path and `MiniDumpWriteDump` itself allocate and take loader locks in-process); only an out-of-process writer would, and that is a scope decision.
  3. Name the stack size and attempt limit. Change the timeout only after measuring a forced crash in Samples or Arena (job-system workers, a larger dump, possibly a slow or antivirus-scanned disk), not only the small R2 probe (about 110 KB, `ReleaseDesign.md:119`); lowering it risks cutting off a legitimate dump.
  4. Put `ShowMessage` inside the `try`.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ2-CORE-03, CQ2-CORE-07, CQ2-X-05
- **Panel discussion:** the shorter timeout is delegated: it shortens a frozen-window failure without changing the C3 message. It now waits for a measured forced crash in a full game.
- **Verification:** confirmed with corrections; severity medium -> low because the trigger is a rare crash path that fail-fast already excludes for most heap corruptions; it remains a rule 3 overclaim. Corrected: the timeout is already named; the claim is also in `ReleaseDesign.md:119`; step 2 does not remove heap use; the timeout change needs a full-game measurement.

#### CQ2-BLD-08 Windows backend copies: `Windows.h` settings in eight files plus two bare includes, the system-error throw written five ways, and a bool that repeats a compile-time capability

- **Severity:** low
- **Category:** slop (duplicates)
- **Frequency:** n/a
- **Rule:** 1, 6
- **Sources:** PLAT-7; CQ-BLD-04
- **Evidence:** `Win32Window.hpp:3-4`, `Win32Input.hpp:3-4`, `Win32EventPump.cpp:1-2`, `Win32GameModule.cpp:1-2`, `Win32AtomicFile.cpp:1-2`, `Win32Paths.cpp:3-4`, `Win32BuildProcess.cpp:1-2`, and `Win32DirectoryWatch.cpp:3-5`, which has drifted (a guarded `NOMINMAX` only, no `WIN32_LEAN_AND_MEAN`); bare in `Win32Random.cpp:3`, `Win32Diagnostics.cpp:4`; `Fail()` twice and hand throws in three files; `InstallCrashHandler`'s bool (`PlatformDiagnostics.hpp:22-25`); the `MoveFileExW` retry loop with unnamed tuning (20 attempts at `Win32AtomicFile.cpp:32`, a 10 ms sleep at `:34`, loop `:27-34`); `96.0f` at `Win32Window.cpp:173`.
- **Fix:**
  1. `RavenPlatform.cmake`: `WIN32_LEAN_AND_MEAN` and `NOMINMAX` as private definitions in the Windows branch.
  2. Two snippets: delete the per-file defines; one `Win32Error.hpp`.
  3. `InstallCrashHandler` returns void; `Log.cpp` tests the capability.
  4. Name the retry constants; `USER_DEFAULT_SCREEN_DPI`.
- **Effort:** S
- **Timing:** now (private files)
- **Overlaps:** CQ-BLD-04

#### CQ2-BLD-09 The platform leak check matches header names case-sensitively and lists only some OS headers

- **Severity:** low
- **Category:** slop (check weaker than it claims)
- **Frequency:** per CI run
- **Rule:** 3
- **Sources:** PLAT-8
- **Evidence:** `scripts/CheckPlatformCode.cmake:13, 35` (lower-case list, case-sensitive match; `<ShlObj.h>` would pass); DbgHelp, bcrypt, windowsx, `vulkan_win32` and `VK_USE_PLATFORM_*` not listed. Today's tree is clean (grep).
- **Fix:** read candidate lines, lower-case them and match a wider list; one ignored probe to confirm it fails on each name.
- **Effort:** S
- **Timing:** now
- **Overlaps:** none

#### CQ2-BLD-10 Every shader build depends on every include, and the content target gates RavenCore: one `.hlsli` edit rebuilds all 29 programs before any engine C++ compiles

- **Severity:** low
- **Category:** slow (build time)
- **Frequency:** per host build after an include edit
- **Rule:** none
- **Sources:** PLAT-9 (re-sequenced in round 2; program count corrected to 29 by RRES)
- **Evidence:** `cmake/RavenContent.cmake:24-26, 41`; `build.ninja:90`; about 100 ms per program for the watcher's dependency pass plus first compile at watch start (`HotReloadDesign.md:308`), used here as a proxy for a build-time compile.
- **Why it matters:** estimate (29 x about 100 ms): about 2.9 s of CPU per include edit (0.3-0.6 s wall with parallelism) in front of the C++ compile.
- **Fix:** first CQ2-BLD-02 step 2 (shader builds then overlap C++). Per-program depfiles only if a measured include edit still costs wall time afterwards, because DXC cannot write dependencies while compiling, so depfiles cost a second process per program.
- **Effort:** S
- **Timing:** later (after CQ2-BLD-02)
- **Overlaps:** CQ2-BLD-02, CQ2-RRES-06, CQ2-RLOOK-04

#### CQ2-BLD-11 The license list and the third-party link line are hand lists beside the per-library settings files

- **Severity:** low
- **Category:** slop (duplicate list; a missed row is a licensing gap)
- **Frequency:** per vendored library added
- **Rule:** 1
- **Sources:** PLAT-10
- **Evidence:** `RavenContent.cmake:131-145` (15 hand rows, also staged into player packages via `:152-153`); `RavenEngine/CMakeLists.txt:26-46`.
- **Fix:** `raven_third_party_license(library file)` appends to a global property from each `raven_add_<lib>`; `RavenContent.cmake` loops over it.
- **Effort:** S
- **Timing:** before the next library is vendored
- **Overlaps:** CQ2-BLD-05

#### CQ2-BLD-12 Packaging and CMake polish: positional tuples in the packager, hand-written sidecar text, x86 presets nothing supports, naming and SDK-pin drift

- **Severity:** low
- **Category:** readability (naming, unmarked persisted format)
- **Frequency:** per package, per configure
- **Rule:** 1, 4
- **Sources:** PLAT-11 (restricted to Windows files); CQ-BLD-11, CQ-BLD-12; ASSET answer on `write-sidecar`
- **Evidence:** `BuildPlayer.py:84, 140, 302, 311, 356, 23-24, 293, 318`; `FetchTestModels.py:156, 186` hand-write `raven-asset 1`; `CMakePresets.json:49-57, 119-134, 173-174, 190-191`; `cmake/GameBuildConfig.hpp.in:9` `Cmake`; SDK version in `windows.yml:50`; `CMakeLists.txt:12` nested generator expression; `CMakeLists.txt:18` no Vulkan version floor.
- **Fix:**
  1. `BuildPlayer.py`: named tuples, a comment on the discarded call, a distinct loop variable, derived marker headers, one default data-folder pattern.
  2. `FetchTestModels.py`: a "file format: ContentIndex.cpp" comment now; later a `RavenSceneTool write-sidecar <file> <kind> <id>` command taking the explicit ID.
  3. Delete the x86 presets.
  4. `windows.yml` only: one SDK version value; a version floor in `find_package(Vulkan)`. `linux.yml` stays untouched.
  5. `CMake` spelling; split the generator expression.
- **Effort:** S
- **Timing:** later (step 1 before the next packaging decision)
- **Overlaps:** CQ-BLD-11, CQ-BLD-12

#### CQ2-BLD-13 The live check runs synchronization validation only with no anti-aliasing and manual exposure, and nothing proves the layer setting catches a hazard

- **Severity:** medium
- **Category:** verification-coverage gap
- **Frequency:** per milestone-exit live check
- **Rule:** none (rule 3 would apply only if a record claimed sync coverage it did not have)
- **Sources:** PLAT-13 and RGAME-11 (merged, both new in round 2)
- **Evidence:** `Test-Windows3DLive.py:196-200` sets `VK_INSTANCE_LAYERS=screenshot;validation` and `VK_LAYER_VALIDATE_SYNC=1` for capture runs only (`:193-195` clear inherited values); `:242-243` (the only validated run uses `--anti-aliasing none`); every other `run_sample` has no layers (`idle()` `:521`, the relocated run `:577`, live-no-layers `:565`). The live-check levels keep manual exposure (`CameraComponent.hpp:57`); automatic exposure is set only in Hall (`SamplesTool.cpp:629`) and Sponza (`:693`). The default anti-aliasing is temporal (`RendererConfig.hpp:31`), so the default graph players see never runs in the live check. Sync-validated Debug runs in all three AA modes are recorded only before V5's Exposure pass and V6's local lights (`VisualQualityDesign.md:363` and `:404`, Overlook); the later records (`:417, 435, 452, 476, 497`) say "no validation message" without stating that synchronization validation was on. The no-AA graph has the compute-then-fragment shape of CQ2-RFRAME-01 (the Exposure pass declares its compute read and barrier in manual mode too, `VulkanFrameRenderer.cpp:465-474`) and reports clean, so whether the layer catches the pattern is unproven. The installed layer (1.4.357) recognizes `VK_LAYER_VALIDATE_SYNC`, naming it in its own deprecation text, so "the setting is not taking effect" is the less likely branch. `VulkanDebugMessenger.cpp:43-45` forwards only WARNING and ERROR, so no layer status message reaches `run.log`. `Raven3DSmoke` (default TAA) runs under sync validation through `Test-Windows3D.ps1:92-107`, but it cannot compile (CQ2-BLD-04) and no M8 record shows it was run.
- **Why it matters:** the default AA path players see has no recent validated synchronization record, and "clean" may mean "not checked". CQ2-RFRAME-01 and V7's GTAO depend on this check.
- **Fix:**
  1. Ignored probe, once: a snapshot with one known barrier removed must produce `SYNC-HAZARD`. Edit only the isolated source copy under `out/live3d-*/source`, never a production engine file (AGENTS.md forbids even temporary edits). This deliberate-hazard run is the repeatable proof (proposal P7); no layer status marker is needed, because INFO messages never reach the log. (Alternatively, enable layer INFO output to a file through environment settings only.)
  2. `Test-Windows3DLive.py`: add two short validated runs on Hall (automatic exposure) in TAA and SMAA, without screenshot comparison, as separate short `run_sample` calls in `main()` so `live()` does not grow. The probe offset material that samples a texture is recorded under CQ2-RRES-01.
  3. Record before and after CQ2-RFRAME-01 in `VisualQualityDesign.md`.
- **Effort:** S
- **Timing:** now (before CQ2-RFRAME-01's fix, so the before state is recorded; the fix does not wait if this takes long)
- **Overlaps:** CQ2-RFRAME-01, CQ2-RRES-01, CQ2-BLD-04, CQ2-BLD-06, AA2-RND-08
- **Verification:** confirmed with corrections; severity medium -> medium because CQ2-RFRAME-01 and V7's GTAO depend on this check. Corrected: the capture-block lines; sync-validated three-mode runs exist before V5 and V6; automatic exposure is not needed for the scene-color hazard; the layer recognizes the setting; category is a coverage gap; step 2's status-message gate cannot work as written and was replaced; the probe edits only the isolated copy.

### 7.9 GAME: sample games, tools, tests and benchmarks

#### CQ2-GAME-01 The 50k benchmark animation still runs through the Samples puzzle loop, reported at 0.5 ms with every object moving

- **Severity:** medium
- **Category:** slow (benchmark-only hot path; hidden coupling to puzzle state)
- **Frequency:** per rotor per frame: 50k rotors only in the benchmark's "all" mode; the default scattered mode animates one pivot in five (10k at 50k, `SamplesTool.cpp:191-192`)
- **Rule:** 7, 8
- **Sources:** RGAME-1; CPU-preparation inclusion confirmed by CORE, DATA and GAME from the code path; CQ-GAME-03
- **Evidence:** `Interaction.cpp:96-114` (three `std::remainder` per unswitched rotor at `:104-105`, a mutable view, an unconditional transform write; every animated pivot has a Y-only rate `{ 0, .65f, 0 }`, `SamplesTool.cpp:210`); `:63-65, 94, 167-168` (the loop runs only with an attempt, unpaused, in free flight; Space toggles Paused, `:77-78`, bound at `SamplesGame.cpp:36`; benchmark scenes always carry `$attempt`, `SampleSceneBuilder.cpp:251`); `RenderingContentDesign.md:591` reports the 0.5 ms without its source, and `:556` says the ignored probe timed the Samples rotator loop outside the app, so the figure is most likely the probe's; CPU preparation includes game Update (`Application.cpp:483` frame clock, `:586` gameplay section, `:675-680` with `game->Update` at `:679`, `:782` work_ns; `Benchmark-Windows3D.py:165-166`). The benchmark reload fixture rewrites `ContinuousRotationSpeed = 1.0f;` (`Benchmark-Windows3D.py:323-326, 335`). The code is unchanged since CQ-GAME-03 (rated medium then); only the measured workload grew with FD-27's every-object case.
- **Why it matters:** if the 0.5 ms holds in the app: about 21-22% of the 2.27-2.40 ms typical frame (p50) and 17-18% of the 2.74-2.88 ms slow frames (p95) (derived); slow-frame headroom against 3.5 ms is 0.62-0.76 ms, so FD-27 is met and the engine budget is unchanged by this fix. It is sample game code under a benchmark-only workload. That it is the largest single-threaded game cost is plausible (the other Samples systems are per-scene trivial) but unrecorded at 50k. In manual runs a Space press or puzzle edit silently stops the measured workload (the tracked benchmark script presses nothing and edits only the speed constant).
- **Fix:**
  1. `Rotators.cpp` (new) plus `Benchmark-Windows3D.py`: move the rotor logic into a `RotatorSystem` that keeps the FreeFlight, Paused and attempt gates (Paused read only when an attempt exists); move `ContinuousRotationSpeed` and the benchmark reload fixture (`Benchmark-Windows3D.py:323-335`) in the same snippet. `Test-Windows3DLive.py:222` edits the pickup rule, which stays. Name the accepted one-frame shift: today switch toggles (`Interaction.cpp:82-93`), rotors (`:96-114`) and doors (`:115-129`) run in that order in one function; a system before Interaction reads switch state one frame late, one after it makes doors read Progress one frame late (either is visually negligible, because `Approach` is continuous). The new `.cpp` makes the first reload after it pay the game's child configure once; the A/B in step 3 must not time that reload.
  2. Wrap an axis only when `|x| > pi_v<float>`, written in float. With `turn = 2*pi_v<float>`, `std::remainder` returns x unchanged for `|x| <= pi` (ties round to even 0), so output is bit-identical for all finite and infinite inputs (a signaling NaN could come back quieted, and NaN cannot occur here).
  3. Measure the system from `frames.systems.csv` at 50k "all" and "scattered" before and after; that file holds totals and call counts over the run (`ECSDesign.md:163`), so record a mean per frame, not percentiles. This also settles whether the 0.5 ms came from the app or the probe; record under the FD-27 follow-up.
  4. Only if still at least 0.3 ms: a per-rotor flag skipping zero axes.
- **Effort:** S
- **Timing:** now (before V10 re-measures the 50k benchmark)
- **Overlaps:** CQ-GAME-03, CQ-GAME-06, CQ2-GAME-09, AA2-PERF-04
- **Verification:** confirmed with corrections; severity high -> medium because FD-27's budget is met with headroom and the cost is sample code under a benchmark-only workload. Corrected: the 0.5 ms is most likely the out-of-app probe's figure; the Update call chain lines; 50k rotors only in "all" mode; the bit-identity claim's scope; step 1 names its ordering shift; step 3 records a mean.

#### CQ2-GAME-02 `EcsBenchmark` measures the single-threaded world pass, has no every-object case, and labels a loop that no longer exists

- **Severity:** low
- **Category:** slow (benchmark measures the wrong thing) and stale label
- **Frequency:** benchmark runs
- **Rule:** 3, 7
- **Sources:** RGAME-2 (re-rated after RFRAME's challenge); CQ-GAME-09
- **Evidence:** `EcsBenchmark.cpp:210-226` (no job system), `:118-123` (one pivot in five), `:158-186` (the "game's rotator loop" is a pre-M1 pattern, and the ported case omits the game's wrap); `RunSize` 238 lines (`:92-329`).
- **Why it matters:** the shipping parallel path is already measured by the tracked full-app benchmark (`FrameTrace.hpp:24-25`, `Application.cpp:712-719`), which V10 reads, so the gap is attribution, not coverage.
- **Fix:**
  1. Now: relabel the world rows "single-threaded"; relabel or delete the stale case; note this in `ECSDesign.md`.
  2. With the next world-pass rewrite (CQ2-DATA-01): split `RunSize`, add a job-system case and an every-pivot case, and model the game's wrap.
- **Effort:** S (step 1); M (step 2)
- **Timing:** step 1 now; step 2 with CQ2-DATA-01
- **Overlaps:** CQ-GAME-09, AA2-PERF-07

#### CQ2-GAME-03 Sample scene and benchmark identity is spread over five tool sites and a script; two switches list the same counts, one with a default that only the other's throw keeps unreachable, and the usage header drifted

- **Severity:** low
- **Category:** slop (duplicate tables; latent silent default on a closed set)
- **Frequency:** n/a (per generation and snapshot)
- **Rule:** 1, 3, 4
- **Sources:** RGAME-3 (step 4 revised); CQ-GAME-10
- **Evidence:** `SamplesTool.cpp:125-136` (counts and columns; `CreateBenchmark` throws for an unlisted count at `:135`), `:736-748` (`BenchmarkId`, whose `default:` at `:746` returns the 100k ID; its only caller, `:826-828`, also calls `CreateBenchmark`, so a wrong ID could be written only if a count were added to one switch and not the other; `CreateSpriteBenchmark` throws likewise at `:228-229` for the sprite ternary at `:795-796`), the scene IDs at `:763, 765, 769, 771, 773, 777, 780`, `:1-11` vs `:831-835` (the usage header lists only `create-benchmark <output> <mesh-count>` while the error text lists `[scattered|contiguous|all] [wall|field] [lights] [shadowed]`: the actual drift), the grid texture ID at `:58`, `:232` and `SampleSceneBuilder.cpp:260` and the alternate texture ID at `:233` and `SampleSceneBuilder.cpp:261`, the content root by convention at `:768, 776, 779` (the comment copied at `:767, 775`, missing at `:779`); `Benchmark-Windows3D.py:20-43` repeats the seven benchmark IDs, the two sprite IDs and the Overlook and Hall IDs (`SHOWCASE`, `:39-42`). Every repeated ID still matches.
- **Fix:**
  1. One benchmark table driving columns, IDs and the error text, as the only place counts are listed, with no `default:` (unknown counts already throw).
  2. One command table driving `main` and the usage text, with a `ContentRootOf` helper and a "file format; never change" note on the IDs.
  3. Name the grid and alternate texture IDs once in `SampleSceneBuilder.hpp`.
  4. Optional: `SaveScene` prints the ID and the script reads it for generated scenes only (no Python parser of the binary header).
- **Effort:** S
- **Timing:** with the next `SamplesTool` edit (CQ2-GAME-04); tools only
- **Overlaps:** CQ-GAME-10, CQ-X-01, CQ2-GAME-04
- **Verification:** confirmed with corrections; severity medium -> low because the default is unreachable today, every ID still matches, and it is tools-only with no runtime or iteration cost. Corrected: the default is a latent drift hazard, not a silent wrong output; texture-ID sites; the showcase IDs are also repeated in the script.

#### CQ2-GAME-04 `SamplesTool` grows by one positional flag per M8 step: `CreateBenchmark` 100 lines with five parameters, `CreateHall` 132 lines

- **Severity:** medium
- **Category:** readability (long functions, flag parameters)
- **Frequency:** n/a (edited by each M8 step)
- **Rule:** 7, 1, 6
- **Sources:** RGAME-4
- **Evidence:** `SamplesTool.cpp:121-220` (`CreateBenchmark`, 100 lines, mixing camera fitting, ground, lights, rows and the animation order; one parameter at `1633f31`; `81bc797` added animation, `f5c5be4` layout and `adcce4f` lights and shadowed), `:798-829` (positional argv, so passing lights also requires the animation and layout arguments; `:804-811` does not check shadowed against lights), `:511-642` (`CreateHall`, 132 lines, mostly flat declarative scene authoring), the shared daylight values (`SunIlluminance`, `SunTemperature`, `SkyLuminance`, `SkyTemperature` at `:673-676` and `:698-701`; the sun directions differ, `:672` vs `:697`, and only Materials sets `Sky.Id`, `:678`), two PRNGs (an inline LCG at `:170-175`, the xorshift `SceneRandom` at `:397-413`); file 284 to 844 lines.
- **Fix (with the next M8 step that edits `CreateBenchmark` or `CreateHall`, expected V7 fog or V8, rule 7):**
  1. First: `BenchmarkOptions` with a parser that rejects `lights > 0` with the wall layout (lights land at y in [near, near+100], z 1-4, `:183-185`, far from the wall at y about 0, with 4-10 m range; the script always passes `0`, `Benchmark-Windows3D.py:216-218`) and rejects `shadowed > lights`; split `CreateBenchmark`.
  2. Then split `CreateHall` (less reviewability gain, since it is flat authoring).
  3. A named `Daylight` preset holding only the four shared values; the LCG as a named class with sequences kept bit-identical (recorded V6 field measurements depend on light placement).
- **Effort:** M
- **Timing:** with the next M8 step that edits these functions
- **Overlaps:** CQ-GAME-04, CQ2-X-02, CQ2-GAME-03
- **Verification:** confirmed with corrections; severity medium -> medium because the function grows with every M8 step and the argv contract is fragile. Corrected: the preset can hold only four shared values; `CreateBenchmark` is split first; the parser rejects `lights > 0` (not any lights argument) with the wall layout and checks shadowed; timing tied to the step that edits the tool.

#### CQ2-GAME-05 Stale comments in the reference game, tools and docs name the wrong key, an unbuilt step, a partial scene list and a vanished loop

- **Severity:** low
- **Category:** slop (stale comments in code developers copy)
- **Frequency:** n/a
- **Rule:** 3
- **Sources:** RGAME-5; CQ-GAME-08, CQ-X-09
- **Evidence:** `SampleComponents.hpp:92` ("F6 swaps its mesh"; the binding is `Key::G` at `SamplesGame.cpp:38`, and F6 is the engine's Preview-mode key, so it actively misleads); `SamplesTool.cpp:509-510` ("unlit markers until local lights exist (V6)"; the torch lights are added at `:543-551`); `SamplesGame.cpp:1-2` (lists Perspective, Gallery, Assemblies, Puzzle and Collection; Physics, Overlook, Hall, Materials and Sponza are missing); `EcsBenchmark.cpp:158` (credits the Query-and-copy loop to "the interaction game", which is gone; the benchmark row itself is a deliberate pre-view baseline compared with the View row at `:178-186`, so only the label changes); `InteractionGame.md:76, 78` (link and name `InteractionGame.cpp`; the constant lives in `Games/Samples/Source/Interaction.cpp:24`); `TextureResources.md:41, 73` (the removed Courtyard: "the live Courtyard workflow" and `--game Courtyard`). The test headers `Tests/RegistryTests.cpp:1-2`, `Tests/HierarchyTests.cpp:1-4` and `Tests/SceneFileTests.cpp:1-2` refer to finished rewrites, but they also state why each test exists under the minimal-tests rule, so at most reword them to present tense (optional).
- **Fix:** comment-only snippets, one per file; the doc lines go in the same batch.
- **Effort:** S
- **Timing:** now
- **Overlaps:** CQ-GAME-08, CQ2-X-03
- **Verification:** confirmed with corrections; severity medium -> low because none has caused a bug and none is on a runtime path. Corrected: citations for the test headers (rewording optional), `TextureResources.md:41`, `InteractionGame.md:76`; the benchmark row is relabeled, not removed.

#### CQ2-GAME-06 Arena's run recorder throws and catches an exception every frame in hosts without user data, including the determinism CTest, and otherwise decodes the profile every frame

- **Severity:** low
- **Category:** slow (exception as control flow)
- **Frequency:** per frame
- **Rule:** 8, 9
- **Sources:** RGAME-6; DATA answer on the contract batch; CQ-API-05
- **Evidence:** `Run.cpp:117-128`; `ArenaSystems.cpp:32-42`; `GameSession.cpp:264-267`; `RavenEngine.cpp:273-279` (determinism check has no user data); at least 1,200 throws per CTest run (derived).
- **Why it matters:** first-chance exception breaks stop every frame in the harness used to debug determinism failures.
- **Fix:**
  1. Arena (two files): return early unless a run just ended or is starting, so the profile is read once per run.
  2. Next contract batch: `GameServices::FindUserData() noexcept` and `SceneAccess::Single<const T>` (no stamping); port Arena's nine read-only `Single` sites and the Samples `Count() != 0` sites to `Single<const T>() != nullptr`. Drop the "O(1) Count" idea (pools hold every live scene's entities).
- **Effort:** S
- **Timing:** step 1 now; step 2 in the next contract batch
- **Overlaps:** CQ-API-05, AA2-GP-05, CQ2-CORE-13

#### CQ2-GAME-07 `SampleSceneBuilder` dereferences unchecked `TryGet` in five places

- **Severity:** low
- **Category:** slop (unchecked dereference in reference tool code)
- **Frequency:** n/a
- **Rule:** 5
- **Sources:** RGAME-7
- **Evidence:** `SampleSceneBuilder.cpp:147, 155, 176, 190, 245`; `Lighting` creates an entity with no transform (`:130-133`).
- **Fix:** a `TransformOf(entity, name)` that throws a message naming the entity; read the beacon through `Has`/`Read`.
- **Effort:** S
- **Timing:** with CQ2-GAME-03
- **Overlaps:** CQ-GAME-01

#### CQ2-GAME-08 Samples camera and demo systems inline tuning numbers and write 2 pi inline at six sites

- **Severity:** low
- **Category:** readability (unnamed tuning in reference code)
- **Frequency:** n/a
- **Rule:** 6
- **Sources:** RGAME-8; CQ-GAME-07 (Samples part only; Arena tuning dropped as out of scope)
- **Evidence:** `FreeFly.cpp:35, 53`; `OrbitCamera.cpp:26-27, 43-44`; `Demo.cpp:67, 72, 75`; `Patrol.cpp:22, 28-29`; 2 pi inline at six sites, five as `2.0f * std::numbers::pi_v<float>` (`FreeFly.cpp:37`, `OrbitCamera.cpp:42`, `Demo.cpp:31`, `Patrol.cpp:22-23`, `Interaction.cpp:103`) and one in double inside `std::fmod` (`Demo.cpp:67-68`); `FreeFly.cpp:46` copies the `Normalize` guard.
- **Fix:** named constants per system (two snippets); `TwoPi` in `Raven/Math` with the next contract batch.
- **Effort:** S
- **Timing:** later (next touch of each file)
- **Overlaps:** CQ-GAME-07, CQ-API-10

#### CQ2-GAME-09 Reference door and switch logic rewrites every switched rotor and door each frame even at rest

- **Severity:** low
- **Category:** slow (O(all) writes where the engine model is O(changed))
- **Frequency:** per door and switched rotor per frame
- **Rule:** 8
- **Sources:** RGAME-9; CQ-GAME-06
- **Evidence:** `Interaction.cpp:96, 112, 115, 126` (mutable views stamp every entity and assign unconditionally); recorded as a known pattern in `PhysicsTests.cpp:361-363`. About seven entities in Puzzle (estimate).
- **Why it matters:** negligible here, but Samples is the template for RTS and RPG gameplay with many doors and toggles.
- **Fix:** with CQ2-GAME-01's split: read through const views and write only when progress changed, with a one-line why.
- **Effort:** S
- **Timing:** with CQ2-GAME-01
- **Overlaps:** CQ-GAME-06, AA2-PERF-02

#### CQ2-GAME-10 Tool helpers re-implement engine ones: a non-atomic file writer, `path::string()` in messages, a duplicated polygon loop

- **Severity:** low
- **Category:** slop (duplicate helpers)
- **Frequency:** n/a
- **Rule:** 1
- **Sources:** RGAME-10
- **Evidence:** `ArenaTool.cpp:54-61, 77-89` vs public `Files::WriteAtomic`; `path.string()` at `ArenaTool.cpp:60, 88`, `SamplesTool.cpp:651` (the UTF-8 helper is private, so public-surface tools cannot follow the M7 rule); `CartModel.cpp:26-48`.
- **Fix:**
  1. `ArenaTool.cpp`: build buffers and call `Files::WriteAtomic`.
  2. Expose a public `PathToUtf8` in `Raven/Core` with the next contract batch; replace the three calls.
  3. `CartModel.cpp`: `Add` forwards to `AddPolygon(std::span)`.
- **Effort:** S
- **Timing:** later (next tool touch); step 2 in the next contract batch
- **Overlaps:** CQ-GAME-04, CQ2-DATA-03

#### CQ2-GAME-11 The Samples reference game polls raw keys for movement and camera orbit, so the code game developers copy is not rebindable

- **Severity:** medium
- **Category:** readability (reference-pattern drift from the engine's input contract)
- **Frequency:** n/a (the pattern is copied into every new game)
- **Rule:** 1 (the reference pattern diverges from the engine's input contract)
- **Sources:** completeness critic (CRIT-3)
- **Evidence:** only five button actions are declared (`SamplesGame.cpp:35-45`); the comment at `SampleSystems.hpp:20-24` ("Mapped actions (FD-29), so a developer key never takes them silently") is accurate for those five (Space, O/F1, G, R, Enter) and says nothing about movement. Raw-key polling: `FreeFly.cpp:25-26` (WASD/QE through `MovementAxis` on raw `context.Input`; the helpers `MovementAxis` and `KeyStep` at `SampleSystems.hpp:72-80`), `OrbitCamera.cpp:25-27` (raw Home and arrow keys through `KeyStep`, next to the mapped `Restart` action), `Demo.cpp:24` (a raw `Key::T` hold). The engine supports axes (`InputMap.hpp:35-42` `ActionKind::Axis`, `:126` `GetAxis`); only Arena, which is not a release target, uses them (`ArenaGame.cpp:46-49`, `Craft.cpp:17`, `Camera.cpp:20`) and has a rebinding screen (`Bindings.cpp:22-23`).
- **Why it matters:** owner direction: input is high priority, and the contract must stay ready for key bindings. A game started from Samples ships fixed WASD movement that FD-29's rebinding feature set cannot reach, and developers learn the wrong pattern from the reference while the right one lives in a harness nobody is told to read.
- **Fix:**
  1. `SamplesGame.cpp` and `SampleSystems.hpp`: declare `MoveX`/`MoveY`/`MoveZ` axis actions bound to D/A, W/S and E/Q with scale +/-1; add a line to the comment at `:20-24` naming them.
  2. `FreeFly.cpp`: read `context.Actions.GetAxis(...)`, and delete `MovementAxis` once nothing else uses it.
  3. `OrbitCamera.cpp` and `Demo.cpp`: `OrbitYaw`/`OrbitPitch` axes and a `RotateMesh` button, keeping `KeyStep`'s tap-plus-hold behavior (a 0.1 rad step on press plus delta while held), for example `(Pressed ? 0.1f * sign(GetAxis) : 0) + GetAxis * delta`, or separate Left/Right buttons; then delete `KeyStep`. Give Home its own `ResetCamera` action rather than folding it into `Restart` (which would make Home restart the scene in free flight, where it is unbound today). With the same default keys, players see no change.
- **Effort:** S
- **Timing:** now (reference code; no scheduled step rewrites it)
- **Overlaps:** CQ2-GAME-05, CQ2-GAME-08
- **Verification:** confirmed with corrections (completeness critic, verified separately); severity medium -> medium. Corrected: the comment at `SampleSystems.hpp:20-24` is accurate for what it lists, so rule 3 does not apply; step 3 must keep `KeyStep`'s tap-plus-hold behavior and not move Home into `Restart`.

## 8. Cross-cutting patterns

#### CQ2-X-01 Rule 1 ("one fact, one place") is broken again in code written after it was adopted

- **Severity:** high (drifted duplicates have already caused defects: the dropped pass column, the unguarded `Normalize` in the light gather, the glTF name rule, and the sidecar reader that cannot read `#`)
- **Category:** slop (duplicates)
- **Rule:** 1
- **Sites:** barrier helper x4 (byte-identical: `VulkanLights.cpp:34-48`, `VulkanReadbackCompute.cpp:15-29`, `VulkanGpuScene.cpp:55-70`, `VulkanMesh.cpp:144-159`; the first two added on 2026-11-30, after rule 1 named "a barrier") and compute pipeline x3 (CQ2-RRES-02); frames in flight x5 (CQ2-RFRAME-08); pass capacity 12 vs 13 (CQ2-RFRAME-02: 12 was enough at `f5c5be4`, and V6 and the depth prepass each added a pass, so only SMAA overflows); caster choice x2 and a dead cluster mapping (CQ2-RFRAME-07; the duplicated part is the slice formula `scale = slices/log2(far/near); offset = -log2(near)*scale`, which `LightClusters.comp.hlsl:37-38` and `Material.hlsli:511` also invert); environment push offsets (CQ2-RLOOK-11); BRDF and equirect math x2 (CQ2-RLOOK-02); C++/HLSL limits (CQ2-RLOOK-04); enums as integers (CQ2-RLOOK-05); kelvin and lighting limits x4 (CQ2-RLOOK-18); `Normalize` guard (CQ2-CORE-01; the threshold differs, `<` vs `<=`, finiteness is missing, and the main gap is the unguarded second `Normalize` of the orthogonalized vector); bindless literal x7 (CQ2-RRES-05); program classification at eight or more sites (CQ2-RRES-04); pipeline create-info x4 (CQ2-RRES-03); device features x3 and bootstrap enumerate helpers (CQ2-RRES-13); lease lookup x6 (CQ2-CORE-02); rotation code x3 (CQ2-CORE-07); file limits x5-7 (CQ2-DATA-03); project writers x2 (CQ2-DATA-02); `raven-*` line readers x4 (CQ2-DATA-10, CQ2-ASSET-15); importer limits and welders (CQ2-ASSET-07); name-path rule x2 (CQ2-ASSET-03); kind facts in AssetStore (CQ2-ASSET-06); version readers in eight pairs (CQ2-BLD-05); harness helpers (CQ2-BLD-06); Windows.h settings x8 (CQ2-BLD-08); benchmark IDs x5 plus a script (CQ2-GAME-03).
- **One fix:** the per-site fixes above (each scheduled once, in its own finding's fix-plan row; this umbrella has no fix-plan row of its own, so the same snippets are not counted twice), plus a process step: add "rules 1, 3 and 7 checked" to each milestone step's checklist, and before a step's first commit list the shared homes it will use (section 9, proposal P1; it amends the owner-adopted `docs/CodingRules.md`, so it stays a proposal, not a delegated change). Timing: the shared `Barrier` helper, the frames-in-flight constant and the pass-capacity check land before V7, which adds compute passes and pass columns that would otherwise copy the four-way `Barrier` and overflow the 12-slot trace again.
- **Verification:** confirmed with corrections; severity high -> high because rule 1 failed in exactly the code written after it was adopted and the drifted copies have caused real defects. Corrected: the pass-capacity drift grew over three commits and affects SMAA only; the cluster sites are a refinement whose shared part is the slice formula; the crash guard is mainly an unguarded second `Normalize`. Sub-findings carry their own verdicts.

#### CQ2-X-02 Rule 7: functions over the ~80-line limit, most grown or written after the rules without the split

- **Severity:** medium
- **Category:** readability (long functions)
- **Rule:** 7
- **Sites (lines, signature to closing brace, at `cfca9dd`; growth measured against `28ba14a`, the commit that adopted the rules):**
  - Grew after the rules: `Application::Run` 481 to 495 (CQ2-CORE-11); `GameSession::Render` 113 to 191 (CQ2-CORE-02); `UpdateWorldTransforms` 84 to 152 (CQ2-DATA-01); `VulkanColorPipeline` constructor 137 to 194 (CQ2-RRES-03); `VulkanTexture` constructor 141 to 169 (CQ2-RRES-01); `DrawFrameWithView` 67 to 124 and `ApplyShaderReloads` 74 to 109 (CQ2-RFRAME-06); `SceneProject::Decode` 101 to 169 (CQ2-DATA-04); `GpuScene::Plan` 63 to 135 and `VulkanGpuScene::RecordPrepare` 57 to 125 (CQ2-RFRAME-06; `VulkanFrameRenderer::RecordPrepare` is 66 lines); `CreateBenchmark` 58 to 100 (CQ2-GAME-04); `live()` 234 to 269 (CQ2-BLD-06).
  - Written already long after the rules: `BuildGraph` 133, frame renderer constructor 128, `RenderGraph::Execute` 118, `BuildMaterial` 102 (CQ2-RFRAME-06); `ScanContent` 158 (CQ2-ASSET-08); `CreateHall` 132 (CQ2-GAME-04); `VulkanLights::Upload` 128, `ComputeShadowCascades` 160, `RavenLocalLights` 99 (CQ2-RLOOK-07).
  - Unchanged since the rules (carried over from CQ-X-05 and CQ-MEDIA-08, not new breaches, and not evidence for proposal P2): `StepWorld` 188 (physics series P2); `UiContext::Draw` 103, `TextSystem::Shape` 111 (CQ-MEDIA-08); `SceneSession::Update` 103 (CQ2-DATA-04); `RunSize` 238 (CQ2-GAME-02).
  - File length, not a function: `Material.hlsli` 673 lines doing two jobs (CQ2-RLOOK-08).
- **One fix:** split each in the commit series of the step that next edits it, as pure moves (the Timing lines above name the step). Section 9 proposal P2 closes the gap that let a step grow a function past the limit without splitting it.
- **Verification:** confirmed with corrections; severity medium -> medium as readability debt on code V7 and V8 will edit. Corrected: five functions are unchanged since the rules and are carried over, not grown; the list is split into grew, written long and unchanged; the threshold is ~80 lines; `Material.hlsli` is a file length.

#### CQ2-X-03 Rule 3: stale comments, error texts and doc lines, several now hiding defects

- **Severity:** medium
- **Category:** slop (stale comments)
- **Rule:** 3
- **Sites:** defects behind comments: `DebugLine.vert.hlsl:25-27` (CQ2-RLOOK-01), `VulkanRenderGraph.cpp:226-233` with `:236-239` (the merge path skips the barrier, and the earlier barrier's destination covered only the first reader, CQ2-RFRAME-01), `VulkanReadbackCompute.hpp:50` with `VulkanReadbackCompute.cpp:219, 222-227` (CQ2-RFRAME-10), `Material.hlsli:302-305` (the shadow filter's footprint, CQ2-RLOOK-09), `ContentIndex.cpp:441-443` (CQ2-ASSET-08). A misleading comment over correct code: `CharacterMovers.cpp:65` mislabels game-written capsule settings as engine-written fields (CQ2-GP-02). Promises the code does not keep: `Log.hpp:30-32` (CQ2-CORE-04), `Win32Diagnostics.cpp:19-21` and `ReleaseDesign.md:119` (CQ2-BLD-07), `JoltJobs.hpp:7-11` (CQ2-GP-03), `Ui.hpp:93-96` (CQ2-ASSET-09), `RenderWorld.hpp:23` (CQ-RND-07), `Physics.md:59`. Stale history: `RenderWorldState.hpp:37, 53, 57` (CQ2-RFRAME-09), `VulkanColorPipeline.cpp:45` (CQ2-RRES-08), `ContentIndex.cpp:29, 124` (CQ2-ASSET-09), `SampleComponents.hpp:92` (CQ2-GAME-05), `JobSystem.hpp:18-27` (CQ2-CORE-05). Docs: `TODO.md:23`, `InteractionGame.md:76, 78, 89-93`, `TextureResources.md:41, 73`, `HotReloadDesign.md:21` and `TextureResources.md:100, 116` (`VulkanClearPass`), `VisualQualityDesign.md:211, 508`, `RenderingContentDesign.md:509`, `AssetSystem.md:147, 50`. (Withdrawn in verification: `Assert.hpp:10-11`, whose abort path does write a report, and `DataError.hpp:9-10`, which promises only that the process ends.)
- **One fix:** each finding's own steps; where the comment hides a code defect (`DebugLine.vert.hlsl`: multiply z with reverse-Z; the render-graph merge: a barrier whenever the new reader's stages are not a subset of `state.Stages`), the code change comes first, in that finding's steps; plus proposal P3 (a convention change searches every reader of that convention).
- **Verification:** confirmed with corrections; severity medium -> medium as a roll-up (the defects are rated in their own findings). Corrected: citations past the end of `VulkanReadbackCompute.hpp` and `VulkanDepthRange.hpp`; `Assert.hpp` and `DataError.hpp` withdrawn; `CharacterMovers.cpp:65` reworded; the render-graph citation widened.

#### CQ2-X-04 Items scheduled "before M6B", "before B4" or "with B5" were skipped, and none is tracked in `TODO.md`

- **Severity:** medium
- **Category:** slop (process: scheduled work lost)
- **Rule:** 7 only for CQ-CORE-12's "delete with B5"; the rest is a process gap (proposal P2)
- **Sites (none appears in `TODO.md` or `ROADMAP.md`; grep count 0 for each):**
  - Missed scheduled steps: CQ-BLD-02/03 "before M6B" (CQ2-BLD-03; `CodeQualityAssessment-2026-11-26.md:1845, 1864, 2344`), AA2-PERF-05 "before B4" (CQ2-CORE-05; `ArchitectureAssessment-2026-11-26.md:2334`), CQ-DATA-05 "during B4" (`CodeQualityAssessment-2026-11-26.md:2369`), AA2-HR-04 "before B5-B7" (CQ2-CORE-06; `ArchitectureAssessment-2026-11-26.md:2340`), CQ-CORE-12 "delete with B5" (the Restore pass and second world pass, `Application.cpp:754-761`; `CodeQualityAssessment-2026-11-26.md:887-889`), CQ-MEDIA-02 step 4 "during M6B" (`TextSystem::Prepare` trial; `:1455`). None landed: `BuildGame.cmake.in` still SHA-256s outputs (`:71-83`) with whole-second timestamps (`:125`), `ParallelFor` is still per-index (`JobSystem.hpp:53-55`), and `ReloadService` still keeps resident bytes (`ReloadService.cpp:186`).
  - "Now" items not taken into the owner's trimmed amendments batch, which deliberately took only "CQ-GAME-01, CQ-BLD-01 and its section 8 Phase 1 rows" (`TODO.md:177`): CQ-DATA-03, CQ-DATA-07, CQ-DATA-11 (timed "now", `CodeQualityAssessment-2026-11-26.md:1051, 1125, 1170`).
  - Deferred by design: CQ-BLD-07 (timed "later", `:1934`; CQ2-BLD-02); the FD-34 follow-up that would delete the interpolation Restore pass and CQ-DATA-05 (RFRAME: keep the previous step-end rows in render-world state and blend in `Place`; a design note after M8, after a trace section shows its cost).
- **One fix:** one tracking table in `TODO.md` with columns ID, fix, "rides with" (a V step, the contract batch, or a named standalone series), and owner, holding only items whose "rides with" step is currently scheduled (AGENTS.md: `TODO.md` lists only active tasks); items deferred indefinitely (CQ-BLD-07, the FD-34 follow-up note) go in the subsystem docs or this assessment, with a link. The table can land now as a docs change; the checklist rule that reads it is proposal P2, which only the owner adopts.
- **Verification:** confirmed with corrections; severity medium -> medium because the lost items include a measured reload-loop cost and a lingering extra world pass. Corrected: the sites are split into missed schedules, untaken "now" items and deliberate deferrals; rule 7 applies directly only to CQ-CORE-12; schedule citations added; the table holds only currently scheduled items.

#### CQ2-X-05 Rule 9 drifts at third-party seams, and its wording disagrees with the Jolt policy

- **Severity:** low
- **Category:** slop (callback contracts)
- **Rule:** 9
- **Sites:** JoltJobs overrides and miniaudio callbacks (CQ2-GP-03), the Vulkan debug messenger (CQ2-RRES-11), the crash writer's `ShowMessage` (CQ2-BLD-07), `SetSimulationPaused` (CQ2-CORE-09), `noexcept` listeners that `push_back` (CQ2-GP-03), the throwing `Submit` reached from Jolt frames (CQ2-CORE-05); still-undocumented lock contract (CQ-CORE-03).
- **One fix:** the per-site fixes plus proposal P4's clarifying clause.

#### CQ2-X-06 Persisted and in-memory hashes are still one byte-wise family, and the byte loop sits on the reload path

- **Severity:** medium
- **Category:** slop (one fact used two ways) and slow (byte-wise hashing on reload)
- **Rule:** 4, 1
- **Sites:** in-memory loops at `GameModule.cpp:34-57` (DLL stamps, CQ-CORE-01), `ReloadService.cpp:31-40, 110-116, 649-652` (`Hash`, `HashContent`), `Application.cpp:234-236`, `GltfModel.cpp:429-437` (new; byte-wise over a whole `ColorVertex` key), `TextSystem.cpp:50-59`, `UiContext.cpp:23-31, 159-162` (the UI and text sites hash short strings, so they are rule 1 consolidation only; a faster digest has no measurable effect there). `ECS::Detail::HashText` (`Component.hpp:122-133`) feeds persisted values (`TypeId`, `Component.hpp:434`; schema lookup from stored type names, `SceneFile.cpp:974`; the `.ravendata` checksum, `UserData.cpp:27-30, 114-120`; the RavenSceneTool checksum, `RavenSceneTool.cpp:54`; `AssetKinds.hpp:51`; `DeriveAssetId`, `ContentIndex.cpp:217-218`, CQ2-ASSET-03) and in-memory IDs compiled into game DLLs (sound IDs, `Sound.hpp:46`; `ActionId`, `InputMap.hpp:29`), and carries no "file format; never change" mark (the only such mark is `Component.hpp:71`, for `FieldKind`), so rule 4's "lives apart" clause fails.
- **Frequency:** the frame-thread cost is `GameModule::Impl::Activate`'s three stamps (`GameModule.cpp:463, 479`), reached from `GameModule::Poll` (`:776-793`) once per activation: derived 24-33 ms (3 x the measured 8-11 ms Debug stamp, `HotReloadDesign.md:350`, Samples DLL, size not recorded) on the Debug host; in Release about 1.3 ms per hash for the 1,476,096-byte `Arena.dll` at about 4 cycles per byte (estimate). `ReloadService`'s hashing runs on its two worker threads: background CPU and change-detection latency, including the 2 s audit (`ReloadService.cpp:27, 335`), not frame time.
- **One fix (delegated, owner: CORE):**
  1. First remove the redundant frame-thread hashing: the worker already hashed the DLL before offering it (`GameModule.cpp:633, 657`), so `Activate` compares size and time against that `expected` stamp and hashes only the copy once (to prove the copied bytes equal `expected.Digest`): three hashes become one in a single-file snippet. Then, optionally, private `Core/ContentDigest.hpp`: a word-at-a-time 64-bit digest for in-memory compares only (file change detection, DLL stamps, the determinism per-process compare, welders); port `GameModule` and `ReloadService` first.
  2. Next contract batch (rule 10: `Component.hpp` is public): `HashText` renamed or aliased `StableHash` with the "file format; never change" mark; every persisted use calls it; classify `Sound.hpp:46` and `InputMap.hpp:29` (stable or in-memory) in the same batch, because game DLLs compile those IDs in. `DeriveAssetId` stays pinned on its own rule.
- **Verification:** confirmed with corrections; severity medium -> medium. Corrected: the frame-thread cost is the three activation stamps on the Debug host; `ReloadService` hashing is background CPU; more `HashText` sites, persisted and in-memory; the UI and text sites are consolidation only; step 1 removes two hashes before speeding any up.

#### CQ2-X-07 Per-frame and per-step scratch is rebuilt instead of reused, in places outside the AA2-PERF-09 inventory

- **Severity:** low
- **Category:** slow (hot-path allocation)
- **Rule:** 8
- **Sites:** FollowUp vectors in the render-world sync and the world pass (CQ2-RFRAME-12, CQ2-DATA-01); render-graph attachment and tick vectors, material-pipeline publish (CQ2-RFRAME-12); environment transitions, per environment rebuild only (CQ2-RRES-02); `InputState` copies and preview names (CQ-CORE-09); per-line log formatting and `GetRecentProblems` copies (CQ-CORE-10); system stats lookups (CQ2-CORE-10); the fixed-step running tick and per-phase command buffers (CQ2-CORE-14); physics per-step vectors (CQ-GP-07); UiText strings (CQ2-ASSET-12); Arena `InIdOrder`, HUD strings, `TraceSystem::Find` (CQ2-GAME-06).
- **One fix:** one idiom: a member scratch container cleared each use, whose inner containers are cleared, never destroyed; add every remaining site to the AA2-PERF-09 inventory in the same commit.

#### CQ2-X-08 Measurement and harness drift weakens the milestone measurements and the V10 exit check

- **Severity:** medium
- **Category:** slop (measurement integrity)
- **Rule:** 1, 3
- **Sites:** dropped SMAA pass column (CQ2-RFRAME-02: `FrameTrace.hpp:38`; `VulkanFrameRenderer.cpp:416-525`, 9 common passes plus 2 TAA, 4 SMAA or 1 no AA; `:999-1004`); two CPU budgets in the docs and an unattributed V6 increase (CQ2-RFRAME-04); a frame-thread stretch counted in CPU preparation but in no stage column (CQ2-RFRAME-12; `VulkanContext.cpp:1014-1017`; preparation is work minus waits, `Benchmark-Windows3D.py:165-166`); `record_submit_ns` not recorded for the FD-27 or V6 50k all-moving runs, although the script reports it (`Benchmark-Windows3D.py:158, 269, 316`) and the docs record it elsewhere (`RenderingContentDesign.md:385`, `GpuDrivenDesign.md:31`, `RendererDesign.md:203-244`) (CQ2-RFRAME-04); the FD-27 rotor figure most likely from an ignored probe (CQ2-GAME-01 step 3); EcsBenchmark rows mislabeled, attribution only, since V10 reads the full-app benchmark (CQ2-GAME-02); sync validation that has not reached the M8 graphs since V5 (CQ2-BLD-13); fixtures matching exact shader lines (CQ2-BLD-06); no load time for Sponza, Materials or Overlook (CQ2-ASSET-01, -02); memory types never logged (CQ2-RRES-10). Bearing on the reload-loop numbers and a manual check rather than on V10: game-edit loop numbers that silently include module scanning after 2026-11-27 (CQ2-BLD-01) and a smoke that cannot compile (CQ2-BLD-04).
- **One fix:** first record the "before" numbers (A2.4 `record_submit_ns` and memory types, A6.2 Sponza and Materials loads) before any fix that changes them, so V10's comparison against M7 keeps its baseline; then land the exact rows A2.1, A2.3, A2.4, A2.5, A2.7, A2.8, A4.4 steps 1-3, A5's CQ2-BLD-01 (landed first) and A6.2, all before V7.
- **Verification:** confirmed with corrections; severity medium -> medium as a summary (the dropped pass is rated in CQ2-RFRAME-02). Corrected: `record_submit_ns` is reported, only not for these runs; the stretch is unattributed, not untimed; the probe point belongs to CQ2-GAME-01; the title and the fix rows are narrowed to the sites they cover.

## 9. Proposed changes to docs/CodingRules.md

Proposals only; the owner adopted the current rules and decides changes. Each is tied to the findings it would have prevented.

**Rules that worked.** Rule 11 (CheckProgram, field aliases, input registration, `AddPass` validation), rule 2 where it was applied (`BodyState`), rule 4 for components and enums, rule 9 in the FD-27 worker lambdas and the asset loader, rule 8 in `VulkanLights::Upload` and the upload batch, rule 5 in game code. The rules that failed are the ones only a reviewer can check: 1, 3 and 7.

- **P1. Rule 1 amendment: name the commonly duplicated facts, and check them in review.** Add to rule 1's list: "a frame-slot count, a pass or view capacity, a limit shared by C++ and HLSL (one `Raven/Limits.hlsli`), an enum mirrored in shaders, a file-size limit (`Core/FileLimits.hpp`), a reader of a `raven-*` text format (`Core/TextFormat`), a device-feature list". Add: "Each milestone step's checklist has the line 'rules 1, 3 and 7 checked' and lists the shared homes the step uses." *(CQ2-X-01, CQ2-RFRAME-02, -08, CQ2-RLOOK-04, -05, CQ2-RRES-02, -13, CQ2-DATA-03, -10, CQ2-ASSET-15.)*
- **P2. Rule 7 amendment: a step does not grow a function past the limit, and scheduled items are tracked.** Change to: "A function that a step edits and that is, or becomes, over about 80 lines or more than one job is split in that step's series. Every item scheduled 'before', 'with' or 'delete with' a step is in `TODO.md`'s tracking table and in that step's checklist." *(CQ2-X-02, CQ2-X-04, CQ2-RRES-03, CQ2-CORE-02.)*
- **P3. Rule 3 amendment: a convention change searches its readers.** Add: "A change to a convention (depth direction, a coordinate frame, a pass list, a record layout) lists every reader of that convention in the commit and updates each." *(CQ2-RLOOK-01, CQ2-RFRAME-01, CQ2-RFRAME-09.)*
- **P4. Rule 9 clarification.** Add: "Inside a Jolt job or on the audio thread, an allocation failure terminates by design, so listeners there may `push_back`; everywhere else a `noexcept` function uses the non-throwing form. A thread entry the OS or a library calls wraps everything in `try`." *(CQ2-GP-03, CQ2-BLD-07, CQ2-RRES-11.)*
- **P5. Rule 4 amendment: derived identities, persisted keys and file headers.** Add: "This includes derived IDs and the name rules that feed them, text keys stored in user data or sidecars (part names, binding keys, bus names), file header offsets, and every reader and writer of a format; one reader and one writer per format, used by tools and scripts too, and a name rule is checked to round-trip through its reader." *(CQ2-ASSET-03, CQ2-ASSET-15, CQ2-GP-10, CQ2-DATA-10, CQ2-DATA-08, CQ2-CORE-13, CQ2-BLD-12.)*
- **P6. New rule 12: engine code that reads scene data uses non-throwing math.** "Engine code that reads authored or game-written data (transforms, lights, materials) never calls a throwing helper on it and never throws and catches per frame; it uses `TryNormalize`-style checks and drops only the bad unit with one log line." *(CQ2-CORE-01, CQ2-DATA-09, CQ2-RLOOK-18.)*
- **P7. New rule 13: checks prove they can fail.** "A check that guards a milestone exit (a validation layer, a smoke, a fixture) is shown to fail once on a deliberately broken input when it is added or changed, is built or run by CI or the exit checklist, and matches markers rather than exact lines of code under edit." *(CQ2-BLD-13, CQ2-BLD-04, CQ2-BLD-06.)*
- **P8. Style note.** "CMake and Python files indent with four spaces; C++ and HLSL with tabs." Today's code already does this (0 tab-indented CMake or Python lines); the note prevents a contract-breaking "fix". *(BLD answer.)*
- **P9. Rule 10 amendment.** Add: "Build settings that are contract inputs (`RavenBuildSettings.cmake`, `RavenGame.cmake`) and host-only types never enter game-PCH headers outside the batch." *(CQ2-CORE-08, CQ2-BLD-01.)*

## 10. Prioritized fix plan

Batches group snippets that touch the same files. "Now" means before V7 starts. Each row is one to three snippets of one to three files.

**Batch A: now, before V7**

| Priority | ID | Fix | Severity | Effort | Timing | Depends on |
|---|---|---|---|---|---|---|
| A1.1 | CQ2-RLOOK-01 | Reverse-Z debug-line nudge (k = 2.5e-4) and the pipeline comment | high | S | now | - |
| A1.2 | CQ2-GP-09 | Re-apply the collider view in `Clear`, with the ordering comment | medium | S | now | - |
| A1.3 | CQ2-GP-05 | Skip the second Jolt build; compare logged hashes | low | S | now | with A1.2 (same function) |
| A1.4 | CQ2-CORE-01 step 1 | File-local checked normalization of both axes and the position in the local-light gather; log once | high | S | now | - |
| A1.5 | CQ2-CORE-03, CQ2-CORE-04 step 1 | Player builds abort into C3; crash log includes recent problems; honest `Log.hpp` comment | medium / low | S | now | CORE-04 step 1 first is nice-to-have, not a blocker |
| A2.1 | CQ2-BLD-13 | Prove sync validation catches a removed barrier (isolated source copy only); add TAA and SMAA runs on Hall in `main()` | medium | S | now | - |
| A2.2 | CQ2-RFRAME-01, CQ2-RRES-01 step 1 | Subset merge rule (or Compile-time union, delegated); vertex stage on texture transitions; before/after record | high / low | S | now | A2.1 for the "before" record, but the fix does not slip past V7 waiting for it |
| A2.3 | CQ2-RFRAME-02 steps 1-3 | `MaxTimedPasses = 32` (headroom); check after `graph.Compile()` in the frame renderer | medium | S | now | - |
| A2.4 | CQ2-RFRAME-04 steps 1-2, CQ2-RRES-10 step 1 | One budget text; split CPU preparation by stage for the V6 field vs lights off; report `record_submit_ns`; log memory types | medium / low | S | now | before any fix that changes these numbers |
| A2.5 | CQ2-BLD-04 | Keep the failed-build DLL hash check GPU-free; move corrupt-DLL rejection and the tracked-scene round trip; delete the smoke; fix the two current doc lines | medium | S | now | - |
| A2.6 | CQ2-GAME-01, CQ2-GAME-09 | `RotatorSystem` with its named ordering shift; bit-identical wrap skip; fixture move; const reads and change-only writes for doors and switched rotors; measure a mean in the app | medium | S | now | - |
| A2.7 | CQ2-GAME-02 step 1 | Relabel EcsBenchmark rows | low | S | now | - |
| A2.8 | CQ2-RFRAME-12 steps 1-2 | Attribute the stretch after `preparation.End()`; render-graph scratch | low | S | now | - |
| A3.1 | CQ2-RRES-02, CQ2-RFRAME-08, CQ2-RRES-13 step 2 | `VulkanCommands.hpp/.cpp` (with `CheckCreation` moved in and `EnumerateVulkan`); `FramesInFlight` | medium / low | S | now | - |
| A3.2 | CQ2-RRES-04 steps 1-2 | Guarded program table with groups and a startup stage check; environment re-bake only for `ToneMapVertex` or `Environment*` candidates | medium | M | now | - |
| A3.3 | CQ2-RRES-03 steps 1-3 | `GraphicsPipelineDesc` (lit-only shared layout owner); port full-screen, debug-line, overlay (with CQ2-RLOOK-12 step 1) | medium | M | now | A3.1 |
| A3.4 | CQ2-RLOOK-04, CQ2-RLOOK-09 steps 0-3, CQ2-RLOOK-05 steps 1-4 | Settle the shadow filter footprint; `Limits.hlsli` with the stride macro; named shadow margins; named enums and flag bits (polish riding the same file) | medium / low | S | now | RLOOK-09 step 0 before its names |
| A3.5 | CQ2-RLOOK-11, CQ2-RRES-05 steps 1-3, 5, 6 | Environment interfaces from `offsetof`; bindless helper; binding-7 constant in `ShaderInterface.hpp`; spec IDs; overlay and debug-line fragment checks (own snippet) | medium / low | S | now | - |
| A3.6 | CQ2-RFRAME-07, CQ2-RFRAME-09, CQ2-RFRAME-10 | Delete the dead cluster mapping; caster and material-pipeline helpers; dead helpers and impossible throw; readback `Take` | low | S | now | - |
| A3.7 | CQ2-RLOOK-02, CQ2-RLOOK-06, CQ2-RLOOK-10 steps 1 and 3, CQ2-RLOOK-14, CQ2-RLOOK-15 step 1, CQ2-RLOOK-17 step 1, CQ2-RLOOK-03 steps 1-2 | `Brdf.hlsli` (prefixed), `Equirect.hlsli`, `Common.hlsli`; sky key compared in one function; Samples shaders on the v3 API; material-file reject; hook note; Invariant on `Color.vert` and a depth-pass trace | medium / low | S | now | - |
| A3.8 | CQ2-RRES-07 steps 1-3, CQ2-RRES-08, CQ2-RRES-11, CQ2-RLOOK-12 steps 2-3 | Dead members (with `DrawIndirectCount`), stale comments, debug messenger `noexcept` | low | S | now | ride A3.1 where files overlap |
| A3.9 | CQ2-RRES-13 step 1 | One required-features fill for selection and creation | low | S | before V7 adds a device feature | - |
| A4.1 | CQ2-BLD-02 steps 1-2, 4-5 | Per-file staging rules with doc updates; staging off RavenCore's order-only path; snapshots skip External | medium | S | now | - |
| A4.2 | CQ2-BLD-03 | Measure; hash outputs only on mismatch; one changed-entries pass keeping both thresholds; child-only glob skip | high (conditional on the measurement) | S | now | after A5's CQ2-BLD-01 for a clean measurement; step 3 before step 4 |
| A4.3 | CQ2-BLD-05, CQ2-BLD-11 | Vendored pins from manifests; license property | low | M | now | - |
| A4.4 | CQ2-BLD-06 steps 1-3 | Harness helpers; insert-after comment-marker fixtures | medium | M | now | before V7's first `RavenShade` edit |
| A4.5 | CQ2-BLD-07, CQ2-BLD-08, CQ2-BLD-09 | Crash handler honesty (with `ReleaseDesign.md:119`); Win32 copies; leak check | low | S | now | timeout change after a full-game forced-crash measurement |
| A6.0 | CQ2-ASSET-15 | Quote-aware sidecar comment strip; `#` round-trip test case | high | S | now | before A6.1 |
| A6.1 | CQ2-ASSET-03, CQ2-ASSET-08 steps 1-2 | FD-23 name-path rule, private ID helper, part-table migration in the fetch script, regenerate scenes, `ModelIdentityTests`; sidecar helper and the duplicate-ID repair fix | medium | M | now | A6.0 |
| A6.2 | CQ2-ASSET-01 step 1, CQ2-ASSET-02 measure | Record Sponza and Materials load and reload | medium | S | now | - |
| A6.3 | CQ2-ASSET-05, CQ2-ASSET-10 step 1, CQ2-DATA-06 | Delete redundant main-thread checks | medium / low | S | now | - |
| A6.4 | CQ2-ASSET-04 steps 1-4 | Fingerprint only what the index reads (with the B0 contract text); JSON-only glTF listing; `ImportModel` result cache in `SceneProject::Impl` | medium | M | now | - |
| A6.5 | CQ2-ASSET-06 steps 1-3, CQ2-ASSET-07 steps 2-4, CQ2-ASSET-09 steps 1-2, CQ2-ASSET-11 steps 1-2 | Kind table columns; `Load(record, colorSpace, ...)`; importer rename; one Raven-owned welder; named material ranges in the private `MaterialFile.hpp`; stale texts; dead members | medium / low | S-M | now | owner answer for CQ2-ASSET-07 step 1 |
| A7.1 | CQ2-CORE-05 steps 1-3, CQ2-GP-03 | JobSystem `Done` flag and `SubmitRange` rollback; Jolt `AddRef` rollback; mark Jolt and audio callbacks | low | S | now | CORE-05 first |
| A7.2 | CQ2-CORE-11 steps 0-3, CQ2-CORE-09 | `GameSession::Extract`; pure moves out of `Application.cpp` (overdue AA2-CORE-02 step 4, CQ-CORE-04 step 2); leftovers | medium / low | M | with the next change that edits `Run` | - |
| A7.3 | CQ2-CORE-13 steps 1-2, CQ2-DATA-02 steps 1-2, CQ2-DATA-03, CQ2-DATA-07 step 1, CQ2-DATA-08 steps 1-2, CQ2-DATA-09 step 1, CQ2-DATA-04 step 1, CQ2-DATA-01 step 1, CQ2-DATA-10 steps 1 and 3 (`static_assert`) | Data and tool consolidation; shared `LineReader` | medium / low | S | now | DATA-10 step 1 after A6.0 |
| A7.4 | Physics series S1-S7 | S1 `StepNanoseconds` and `<chrono>` (CQ-GP-10); S2 dead includes (CQ2-GP-08); S3 `Classify`, names, gravity (CQ2-GP-02); S4 terminal speed (CQ-GP-12 step 2); S5 PickWorld steps 1-3 (CQ-GP-03); S6 Jolt/audio `noexcept` (in A7.1); S7 `SendStop` (CQ2-GP-06 step 1) | medium / low | S | now | run PhysicsTests, InputMappingTests, AudioVoicesTests per snippet |
| A7.5 | CQ2-GP-04 steps 1-2, CQ2-GAME-06 step 1, CQ2-GAME-05, CQ2-GAME-07, CQ2-GAME-11, CQ2-GP-10 | Audio update every iteration; Arena early return; stale comments; checked reads; Samples axis actions; reject `/` in context names | medium / low | S | now | - |
| A7.6 | CQ2-X-06 step 1, CQ2-CORE-06 | Activation hashes the copied DLL once against the worker's stamp (optional private in-memory digest); then digests instead of resident bytes (full D3 audit kept); import wake-up | medium | M | X-06 step 1 now; CORE-06 before the next milestone | X-06 step 1 before CORE-06 |
| A7.7 | CQ2-X-04 | `TODO.md` tracking table of currently scheduled items | medium | S | now | - |

CQ2-X-01, CQ2-X-02, CQ2-X-03, CQ2-X-05, CQ2-X-07 and CQ2-X-08 have no rows of their own: their snippets are the rows of the findings they list (CQ2-X-05's rule 9 clause is proposal P4; CQ2-X-07's inventory additions ride each site's commit). CQ2-X-06 step 1 is row A7.6; its step 2 is in batch A5.

**Batch A5: the pre-V7 contract batch** (one batch, so games rebuild once; rule 10)

CQ2-BLD-01 (`CMAKE_CXX_SCAN_FOR_MODULES OFF`); CQ2-CORE-01 step 3 and CQ2-DATA-09 step 2 (`TryNormalize`, world-matrix contract); CQ2-RLOOK-05 step 5 and CQ2-RLOOK-18 step 1 (typed enums, named lighting limits); CQ2-RRES-07 step 4 (dead camera headers, `VulkanContext.hpp` fixes); CQ2-CORE-08 (`LogSession` out of `Log.hpp`); CQ2-GP-04 step 3 (`GetClip`, no friend); CQ2-GAME-06 step 2 (`FindUserData`, `Single<const T>`); CQ2-ASSET-09 step 3 and CQ-MEDIA-01 step 2 (Font/Weight reserved, `Edges` rename, the `Model.hpp:43-44` comment); CQ2-ASSET-11 step 3 (`Images::Load`); CQ2-DATA-07 step 2 (after CQ2-BLD-04); CQ2-DATA-02 step 3; CQ2-DATA-10 step 3 (bus names beside the enum in `Sound.hpp`); CQ2-X-06 step 2 (`StableHash`, with `Sound.hpp:46` and `InputMap.hpp:29` classified); CQ2-GAME-10 step 2 (public `PathToUtf8`); CQ-GP-11, CQ-API-02, -04, -06, -08, -11, -14. Land CQ2-BLD-01 first inside the batch so the game-edit loop is re-measured without scanning.

**Batch B: with V7** (in V7's commit series, before or alongside its first edit of each file)

| ID | Fix | Severity | Effort |
|---|---|---|---|
| CQ2-RRES-06 steps 1-2, then CQ2-ASSET-13 | Decode-reported inputs and material includes, before V7's first `Material.hlsli` edit; then `.bin` buffers as inputs and the `AssetSystem.md:150` update | medium / low | M |
| CQ2-RLOOK-08, CQ2-RLOOK-16 | Split `Material.hlsli` into contract plus internal `Shadows.hlsli` and `LocalLights.hlsli` in the shader root; prefix the shader structs | medium / low | M |
| CQ2-CORE-02, CQ2-RLOOK-18 steps 2-3, CQ2-CORE-01 step 2, CQ2-CORE-12 | `Scene::TryUseAsset` for the six lookups; split `GameSession::Render`; private `SceneLightingBuild` with non-throwing per-unit fallback; presented-frame pick | medium | M |
| CQ2-RFRAME-05, CQ2-RFRAME-06 items 1, 2, 4 | Pipelines held whole with a separate format key; `DrawFrameWithView` and `BuildGraph` split; shader-interface file | medium | M |
| CQ2-RRES-06 steps 3-5 | Stop token through the material compiles; vertex compile as a job; measure the scan, then a parallel `CompileShader.cmake` | medium | M |
| CQ2-RFRAME-03 steps 1-2 | Descriptor writes on change; readback only with metrics | low | S |
| CQ2-BLD-06 step 4 | Split `live()` and Benchmark `main()` | medium | M |
| CQ2-GAME-04, CQ2-GAME-03 | `SamplesTool` options (split `CreateBenchmark` first), daylight preset; one benchmark and command table (with the next M8 step that edits the tool) | medium / low | M |

**Batch C: with V8**

CQ2-RLOOK-07 (local-light function splits), CQ2-RLOOK-13 (cluster pass), CQ2-RLOOK-10 step 2 (`View.hlsli`), CQ2-RLOOK-17 step 2 (offset time), CQ2-RRES-03 steps 4-5, CQ2-RRES-05 step 4 and CQ2-RLOOK-15 steps 2-3 (color pipeline table, one vertex attribute table, shared layouts, material depth pipelines), CQ2-RFRAME-06 item 3 (`Plan` split, with the first step that edits `Plan`), CQ2-RFRAME-11 (render-world binding/content split). Bloom fits the established one-pass-with-own-mips pattern of the Environment pass, so it needs no graph mip support (CQ2-RFRAME-02).

**Batch D: with V10**

CQ2-RFRAME-04 step 3 (record memcpy: a ring span or direct writes by the sync workers, if measured), CQ2-RRES-12 (shared shadow atlases, measured), CQ2-RLOOK-09 step 4 (margins from the selected filter), CQ2-RLOOK-18 step 4 and CQ2-ASSET-14 step 2 (lighting guide ranges), CQ2-DATA-08 step 3, CQ2-CORE-05 step 4 (spin A/B), CQ2-RLOOK-03 steps 3-4 (only if the trace shows vertex ALU or record reads).

**Later or on a trigger**

CQ2-ASSET-01 steps 2-5 and CQ2-ASSET-02 build (development-iteration work, on the A6.2 measurement; not an M8 gate); CQ2-DATA-01 steps 2-4 and CQ2-GAME-02 step 2 (with AA2-ECS-03); CQ2-DATA-04 steps 2-3 and CQ2-DATA-10 step 2 (with the next edit of each function or reader); CQ2-CORE-14 (with the next edit of each file); CQ2-DATA-05 (measure first); CQ2-RRES-09 (before a measured slow model load); CQ2-RRES-01 step 2 (texture-format step); CQ2-GP-01 (measure, then a design note only if large); CQ2-GP-07 (FD-29 gamepad); CQ2-GP-06 step 2 (C8 streaming); physics series P1-P4 (CQ-GP-05, CQ-GP-02, CQ-GP-07; back to back before the crowd milestone or AA2-PERF-02 step 2, with the DeterminismCheck CTest unchanged after each); the FD-34 follow-up design note (CQ2-X-04); CQ2-BLD-10, CQ2-BLD-12, CQ2-CORE-07, CQ2-CORE-10, CQ2-GAME-08, CQ2-GAME-10, CQ2-ASSET-12, CQ2-ASSET-14 step 1; CQ2-ASSET-06 step 4 (with the next file-backed kind).

**Tests.** One new tracked test only: `Tests/ModelIdentityTests.cpp` (CQ2-ASSET-03, with CQ2-ASSET-15's `#` round-trip cases), because CQ2-ASSET-03 step 1 rewrites exactly the behavior it pins. Everything else is checked through the existing live check, benchmarks, CTests and hand checks named in each finding; the measurement-only live-check step once proposed in CQ2-RRES-04 was dropped under the minimal-tests rule.

## 11. Decisions

### 11(a) Owner questions: 1

**Q1. Model import limits (CQ2-ASSET-07 step 1).** Today both formats cap the model file itself at 64 MiB (so a `.glb` with embedded buffers over 64 MiB fails), a `.gltf`'s external `.bin` buffers may each reach 1 GiB, and an `.fbx` additionally has a 128 MiB parser memory cap. Triangles: a glTF model accepts up to 16M, an FBX model 262,144. Designers see the difference: the same 300k-triangle building loads as glTF and fails as FBX. Because there is no content cook (O5), players decode `.fbx` and `.glb` at load too, so these limits also bound shipped games.

- **Recommended: (a) one higher triangle limit for both formats** (16M, the existing glTF value), with the 64 MiB model-file limit and 1 GiB external-buffer limit kept, and the FBX parser cap raised to match. Strengths: no model that loads today stops loading; FBX gains the room the M8 showcase content needs; one triangle number goes in the designer docs. Cost: a 16M-triangle model takes about 2.9 GB of unwelded corners while importing or loading (derived: 16M x 3 x 60 B) plus the weld map, in shipped games as well as in development. Raising the model-file limit itself above 64 MiB would also need per-kind read limits (today one 64 MiB limit applies to every asset kind) and is not part of this option.
- (b) One lower triangle limit for both (262,144). Strengths: bounded import memory and time; catches accidental raw scans early. Cost: the Sponza-class glTF content could stop loading, and designers lose capability they have today.
- (c) Keep separate limits and document both. Strengths: no code change. Cost: the inconsistency stays and must be explained to every designer.

### 11(b) Technical choices recommended as delegated

Recorded as delegated under the owner's rule (judged by business alignment and expandability).

1. **Render-graph merge rule (CQ2-RFRAME-01):** the subset rule instead of a separate visibility mask, because the stage set already equals the visible set under it while every read shares one access type (one fact, one place); or, equally small and with no extra barrier, `Compile` ORs every later same-layout reader's stages into the first read barrier's destination. The implementer picks one and records it.
2. **`MaxTimedPasses = 32` in Core, enforced in the frame renderer right after `Compile` (CQ2-RFRAME-02):** Core must not include Vulkan, and the generic render graph stays free of one consumer's trace layout; 32 is headroom (bloom fits one pass with its own mips), not a pass-count prediction.
3. **CPU budget text (CQ2-RFRAME-04):** 3.5 ms slow frames (p95) plus "no regression against M7", stated once in section 9 of `VisualQualityDesign.md`; the "5 ms" figure is a share statistic, not a budget.
4. **Shared homes:** `VulkanCommands.hpp/.cpp` for Vulkan helpers (RRES); `FramesInFlight` in `VulkanFrameTimeline.hpp` (RFRAME); `Raven/Limits.hlsli` for C++/HLSL limits (RLOOK; `.hlsli` so the existing glob rebuilds shaders); binding and specialization IDs in `ShaderInterface.hpp` (RRES); program groups as a `ShaderLibrary` table column (RRES); file limits in `Core/FileLimits.hpp` (DATA).
5. **Raven3DSmoke deleted, not repaired (CQ2-BLD-04):** its failed-build DLL check stays runnable without a GPU (for CI, per AA2-BLD-03), its other unique checks move into the live check or `SceneFileTests`; maintaining a second copy of the engine pipeline is what let it rot.
6. **Fatal C++ errors in player builds abort into the existing C3 report (CQ2-CORE-03):** the player-visible text is exactly C3's. It is a player-visible change (a crash dialog where the window used to close silently), named here for the joint review.
7. **Crash-report timeout shortened to a named value (CQ2-BLD-07):** shortens a frozen-window failure without changing the message; the value is chosen only after a forced crash is measured in Samples or Arena.
8. **Lighting data errors fall back per unit (CQ2-RLOOK-18):** a bad light, sun/sky or look value falls back only that unit with one log line and no per-frame throw; applies FD-06 more closely and changes nothing for valid scenes.
9. **World matrices stay unmarked in the world pass (CQ2-DATA-09):** readers check with non-throwing math; marking would add per-entity cost on the 50k path and break descendant recomposition.
10. **glTF name-path rule changed to FD-23's plain `(unnamed)` and `#n`, and Sponza/Materials regenerated now (CQ2-ASSET-03),** after the sidecar reader handles `#` (CQ2-ASSET-15), with one tracked identity test and a part-table reset in the fetch script; nothing has shipped, and the cost grows with every import.
11. **Hash families split (CQ2-X-06):** remove two of the three activation hashes first; a private in-memory digest for change detection; `StableHash` for persisted values.
12. **Module scanning off (CQ2-BLD-01):** the repository uses no C++ modules; re-enable per target if modules are adopted.
13. **Rotor wrap skip (CQ2-GAME-01):** bit-identical for all finite and infinite inputs.
14. **No per-file optimization in Debug (CQ2-GP-01):** it cannot coexist with `/RTC1` and `/ZI`; measure first, and any switch is opt-in.
15. **Depth prepass (CQ2-RLOOK-03):** add Invariant to `Color.vert` now; a separate position-only program only if a trace shows vertex ALU or record reads and a measured saving.
16. **`Single<const T>` instead of an O(1) `Count` (CQ2-GAME-06):** scene-scoped counts would need per-scene bookkeeping on every structural change.
17. **Material includes as reload inputs, with V7 before its first `Material.hlsli` edit (CQ2-RRES-06):** keeps running watched sessions current; captures already compile from current source.
18. **The ignored External test models stay staged, through per-file rules, but leave snapshots (CQ2-BLD-02).**
19. **Picking stays on Jolt; V8's object-ID image is for outlines only (CQ-GP-03 follow-up):** FD-34 decided this; using the ID image for picking would reverse it and would be a scope question.
20. **No style change for CMake or Python (proposal P8):** four-space indentation is consistent today; changing it would rewrite contract inputs.
21. **The reload audit keeps D3's full 2 s re-read, made cheap with digests (CQ2-CORE-06):** a budgeted round-robin audit would stretch detection of timestamp-preserving edits to about 30 s for Sponza, reversing an owner decision, so it is not adopted without an owner question.
22. **One shared `raven-*` line reader with per-format unknown-key behavior (CQ2-DATA-10, CQ2-ASSET-15):** the quote-aware comment strip is the fix for the sidecar data loss.
23. **Input context names may not contain `/` (CQ2-GP-10):** the saved-bindings key splits on it; action names stay unrestricted because they round-trip.
24. **The Samples reference game uses axis actions for movement and orbit with the same default keys (CQ2-GAME-11):** players see no change; Home gets its own `ResetCamera` action.
25. **Environment re-bake gated on `ToneMapVertex` or `Environment*` candidates, keeping one full-screen reload group (CQ2-RRES-04):** a per-pipeline group split cannot express the shared vertex program.

## 12. Disputed or unverified items, and scope

**Settled disputes (lead rulings, updated by the verification round).**

- CQ2-RFRAME-01 stays high on the specification: the fragment reads race the attachment writes every frame. The "validation would report it" evidence was withdrawn (GP, GAME) and replaced by CQ2-BLD-13; the fix does not wait for that proof past V7.
- CQ2-BLD-04 (smoke) is medium, not high (GAME's argument): most coverage is duplicated, the harm is the current docs; the build-only DLL check and the tracked-scene round trip must not be lost.
- CQ2-ASSET-01 and CQ2-ASSET-02 are medium until a Sponza load time is recorded (ASSET agreed); neither is a V10 gate.
- CQ2-BLD-02 is now medium: the lead's earlier "200 ms bar" is not in the severity rubric, and a host build is not the reload loop.
- CQ2-BLD-03 stays high only on the condition the 2026-11-26 verification set: `RAVEN_RELOAD_TRACE` must show 60 ms or more of output hashing plus verify_globs.
- CQ2-RFRAME-03 is low (static Prepare recorded at 0.02 ms in Hall); CQ2-GAME-02 is low (the shipping path is measured by the full-app benchmark); CQ2-GP-01 is low and measure-only.
- CQ2-RRES-04's slow half is limited to a development-only environment re-bake of under 2 ms GPU; the registry part carries the medium.
- CQ2-DATA-07: `Scene::GetAsset` has one caller, in the uncompilable smoke; delete it after the smoke.
- CQ2-ASSET-05's fix is deletion, not metadata plumbing (CORE); it is not shown to explain the recorded 33-35 ms Debug reload frames.
- CQ2-CORE-05: the "DXC compiles starve frame jobs" clause was dropped (ASSET); the notify-after-return stands but is benign on MSVC.
- CQ-API-05's "O(1) Count" step was dropped (DATA).
- Program count is 29 (enum, table and CMake rows agree); "about 25" and "30" were wrong.
- Debug-line cutoff: 83 m with the default lens, not 500 m (GP).

**Refuted in verification.** No finding was refuted. Three were rated "overstated" and kept at low severity with corrections (`CQ2-RLOOK-03`, `CQ2-CORE-04`, `CQ2-ASSET-13`). Withdrawn sub-claims: the "conservative NVIDIA driver" explanation and V7's "compute GTAO" (CQ2-RFRAME-01); "has already caused a measurement bug" (CQ2-RFRAME-02); "two mappings can disagree" (CQ2-RFRAME-07, the first is dead); the non-ASCII throw scenario (CQ2-DATA-03); `Assert.hpp:10-11` and `DataError.hpp:9-10` as broken promises (CQ2-CORE-03, CQ2-X-03); the per-pipeline full-screen group split (CQ2-RRES-04); the budgeted round-robin audit (CQ2-CORE-06); "V10 measures Sponza" (CQ2-ASSET-01, -02); the mesh-name fallback for unnamed glTF nodes (CQ2-ASSET-03); V7 A/B captures comparing two lighting models (CQ2-RRES-06); the "1-1.7 ms" prepass saving (CQ2-RLOOK-03).

**Verification pass results.**

| ID | Verdict | Severity (panel -> final) | Main correction |
|---|---|---|---|
| CQ2-RFRAME-01 | confirmed with corrections | high -> high | Barrier count per mode; no driver claim; any fragment read after the compute reads inherits the gap; Compile-time alternative |
| CQ2-RFRAME-02 | confirmed with corrections | high -> medium | Overflow began at `cfca9dd`, SMAA only, no recorded column lost; check moves to the frame renderer |
| CQ2-RFRAME-04 | confirmed with corrections | medium -> medium | Budget citations; V6 reading is a different scene; memcpy predates V6; step 3 is a seam change |
| CQ2-RFRAME-05 | confirmed with corrections | medium -> medium | Line ranges; the formats and mode need a home |
| CQ2-RFRAME-06 | confirmed with corrections | medium -> medium | Seven jobs; item timings; four functions left until a step edits them |
| CQ2-RFRAME-07 | confirmed with corrections | medium -> low | The first cluster mapping is dead; delete it; comment citation |
| CQ2-RFRAME-08 | confirmed with corrections | medium -> low | Four of five constants post-rule; mismatch fails loudly |
| CQ2-RLOOK-01 | confirmed with corrections | high -> high | Line numbers; one k chosen; restart check split from CQ2-GP-09 |
| CQ2-RLOOK-02 | confirmed with corrections | medium -> medium | Sites; prefixed helpers; `EnvironmentPi` handled |
| CQ2-RLOOK-03 | overstated | medium -> low | Saving unsupported (dead varyings stripped, shared fetch); lead with Invariant and a trace |
| CQ2-RLOOK-04 | confirmed with corrections | medium -> medium | More consumers; integer tile; stride macro |
| CQ2-RLOOK-05 | confirmed with corrections | medium -> low | Pinned append-only enums; new shapes are beyond M8 |
| CQ2-RLOOK-06 | confirmed with corrections | medium -> low | Defaulted `operator==` would not compile; compare in one function |
| CQ2-RLOOK-07 | confirmed with corrections | medium -> medium | Duplicated, not drifted; V8 editing `Upload` is likely only |
| CQ2-RLOOK-08 | confirmed with corrections | medium -> medium | Internal headers in the shader root, not `Raven/` |
| CQ2-RLOOK-09 | confirmed with corrections | medium -> medium | Filter footprint is asymmetric; settle it before naming |
| CQ2-RLOOK-11 | confirmed with corrections | medium -> low | Shader-side drift is caught; only C++-only drift is latent |
| CQ2-RLOOK-18 | confirmed with corrections | medium -> medium | Two behaviors, not three; the fallback also resets exposure; FD-06 basis |
| CQ2-RRES-02 | confirmed with corrections | medium -> medium | `CheckCreation` is the source; fifth inline barrier |
| CQ2-RRES-03 | confirmed | medium -> medium | Sprite factory calls added |
| CQ2-RRES-04 | confirmed with corrections | medium -> medium | Eight sites; re-bake is small; one-condition fix; live-check step dropped |
| CQ2-RRES-05 | confirmed with corrections | medium -> medium | Binding-7 constant stays in `ShaderInterface.hpp` |
| CQ2-RRES-06 | confirmed with corrections | medium -> medium | Developer-visible staleness only; not a V7 entry condition; step 3 split |
| CQ2-CORE-01 | confirmed with corrections | high -> high | Non-finite second trigger; check `Position`; log once |
| CQ2-CORE-02 | confirmed with corrections | medium -> medium | Reuse `Scene::TryUseAsset`; rule 2 loose |
| CQ2-CORE-03 | confirmed with corrections | medium -> medium | No comment promises a report; behavior gap; line numbers |
| CQ2-CORE-04 | overstated | medium -> low | The handler's ordering makes the window narrow |
| CQ2-CORE-05 | confirmed with corrections | medium -> low | UB benign on MSVC; overdue AA2-PERF-05 steps; smaller rollback fix |
| CQ2-CORE-06 | confirmed with corrections | medium -> medium | D3 audit kept; about 60 MB for Sponza; no budgeted audit |
| CQ2-CORE-11 | confirmed with corrections | medium -> medium | Extract range; timing tied to the next `Run` edit |
| CQ2-DATA-01 | confirmed with corrections | medium -> medium | Narrower hidden rule; negligible cost; step 1 stated safely |
| CQ2-DATA-02 | confirmed with corrections | medium -> medium | The two writers already format differently |
| CQ2-DATA-03 | confirmed with corrections | medium -> medium | Non-ASCII scenario refuted; sidecar-limit drift added |
| CQ2-DATA-04 | confirmed with corrections | medium -> low | `SceneSession::Update` predates the rules; two shared lookups |
| CQ2-ASSET-01 | confirmed with corrections | medium -> medium | V10 does not measure Sponza; arithmetic; rule 8 dropped |
| CQ2-ASSET-02 | confirmed with corrections | medium -> medium | FD-22 keeps the preload synchronous; workers attach after the first scene |
| CQ2-ASSET-03 | confirmed with corrections | high -> medium | Untracked sidecars; migration step; FD-23's plain rule; private ID helper |
| CQ2-ASSET-04 | confirmed with corrections | medium -> medium | 29.6 MB parsed twice; scene saves are the main trigger |
| CQ2-ASSET-05 | confirmed | medium -> medium | Cost falls on `.glb` and large textures |
| CQ2-ASSET-06 | confirmed with corrections | medium -> medium | Silent fall-through defaults; step 2 needs the color space |
| CQ2-ASSET-07 | confirmed with corrections | medium -> medium | Both main files capped at 64 MiB; Raven-owned welder; Q1 corrected |
| CQ2-ASSET-08 | confirmed with corrections | medium -> medium | Latent duplicate-ID repair bug; split optional |
| CQ2-ASSET-09 | confirmed with corrections | medium -> medium | `AssetSystem.md:50`; `VisualQualityDesign.md:211` dropped here |
| CQ2-ASSET-13 | overstated | medium -> low | Already documented at `AssetSystem.md:150`; double read to handle |
| CQ2-GP-02 | confirmed with corrections | medium -> medium | Misleading comment over correct code; carried-over items |
| CQ2-GP-09 | confirmed with corrections | medium -> medium | Nothing reports "on"; more `Clear` sites; ordering comment |
| CQ2-BLD-01 | confirmed with corrections | high -> high | 0.6-0.72 s recorded; cause `2ac719b`; reload share unconfirmed |
| CQ2-BLD-02 | confirmed with corrections | high -> medium | 157 MiB; host builds are not the reload loop; doc lines |
| CQ2-BLD-03 | confirmed with corrections | high -> high (conditional) | Derivation shown; thresholds deliberate; step order and stamp change |
| CQ2-BLD-04 | confirmed with corrections | medium -> medium | Keep the build-only check GPU-free; keep the scene round trip |
| CQ2-BLD-05 | confirmed with corrections | medium -> low | Per-configure only; eight pairs; CI still catches a wrong copy |
| CQ2-BLD-06 | confirmed with corrections | medium -> medium | Fixture at `:651`; insert-after markers; documented `--parallel 4` |
| CQ2-BLD-07 | confirmed with corrections | medium -> low | Rare trigger; pruning order does not remove heap use |
| CQ2-BLD-13 | confirmed with corrections | medium -> medium | Earlier three-mode records exist; status-message gate replaced by the hazard probe |
| CQ2-GAME-01 | confirmed with corrections | high -> medium | Budget met; benchmark-only workload; 0.5 ms likely the probe's |
| CQ2-GAME-03 | confirmed with corrections | medium -> low | Default unreachable today; every ID still matches |
| CQ2-GAME-04 | confirmed with corrections | medium -> medium | Four shared preset values; split `CreateBenchmark` first |
| CQ2-GAME-05 | confirmed with corrections | medium -> low | No bug, no runtime path; test headers optional |
| CQ2-X-01 | confirmed with corrections | high -> high | Pass drift over three commits; cluster refinement; no own plan row |
| CQ2-X-02 | confirmed with corrections | medium -> medium | Five functions unchanged since the rules |
| CQ2-X-03 | confirmed with corrections | medium -> medium | Past-end citations; two promises withdrawn |
| CQ2-X-04 | confirmed with corrections | medium -> medium | Sites split by cause; rule 7 only for CQ-CORE-12 |
| CQ2-X-06 | confirmed with corrections | medium -> medium | Frame-thread cost is Debug activation; remove two hashes first |
| CQ2-X-08 | confirmed with corrections | medium -> medium | `record_submit_ns` is reported elsewhere; exact fix rows |
| CQ2-ASSET-15 (critic) | confirmed | high (new) | Reachable today through glTF names containing `#` |
| CQ2-DATA-10 (critic) | confirmed with corrections | medium (new) | Bus impact needs an unedited name table; per-format unknown keys |
| CQ2-GAME-11 (critic) | confirmed with corrections | medium (new) | The comment is accurate; keep tap-plus-hold; Home gets its own action |
| CQ2-RRES-13 (critic) | confirmed with corrections | low (new) | Flag removal folded into CQ2-RRES-07; creation does not fail |
| CQ2-CORE-14 (critic) | confirmed with corrections | low (new) | Per-record vector is CQ-GP-11; no public-header change |
| CQ2-GP-10 (critic) | confirmed with corrections | low (new) | Only `/` in context names breaks the key |

Citation checks corrected 26 references in place (among them `VulkanReadbackCompute.hpp:50`, `VulkanDepthRange.hpp:43-45`, `VulkanDrawQueue.hpp:67-68`, `Wave.hlsl:1-4, 6, 28`, `ShadowCascades.cpp:117`, `DataModelDesign.md:692`, `Win32AtomicFile.cpp:27-34`, `GameBuildConfig.hpp.in:9`, `Material.hlsli:651`, `HotReloadDesign.md:308`, `Model.hpp:43-44`, `UiContext.cpp:254-574`, `VulkanFrameRenderer.cpp:662`, `JobSystem.cpp:50-81`, `GameModule.cpp:246`). The follow-up-table check covered 78 rows and corrected six (CQ-X-03, CQ-VK-09, CQ-DATA-10, CQ-RND-06, CQ-BLD-04 and the counts line).

**Unverified (estimates or reading only).**

- Nothing was built or run. The two Raven3DSmoke compile errors, CQ2-RLOOK-01's hidden outlines, CQ2-GP-09's blank view, CQ2-CORE-01's crash and CQ2-ASSET-15's sidecar failure are confirmed by reading and arithmetic only.
- Whether synchronization validation catches a removed barrier in the live check (CQ2-BLD-13 step 1); the installed layer recognizes the setting.
- The VMA memory type chosen for the upload ring and readbacks on the laptop (derived: system RAM) and the PCIe share of Prepare (CQ2-RFRAME-04); what caused V6's CPU increase.
- Whether the 0.5 ms rotor-loop figure came from the app or the ignored probe (CQ2-GAME-01 step 3); the documents point to the probe.
- The module-scan share of the game-edit loop (CQ2-BLD-01): the 2026-11-25 and 2026-11-27 loop records are nearly equal, which weakly argues against a large share.
- Output hashing cost (CQ2-BLD-03, derived 98-180 ms), JobSystem spin cost and any GPU-clock effect (CQ2-CORE-05), Sponza load and reload times (CQ2-ASSET-01, -02), teardown cost (CQ2-DATA-05), whether the depth prepass is vertex-bound and whether DXC can emit Invariant (CQ2-RLOOK-03; the SPIR-V decoration counts were not re-verified), the shadow filter footprint on screen (CQ2-RLOOK-09), the Jolt double-build cost (CQ2-GP-05), VRAM totals (CQ2-RRES-12) and the per-step allocation counts (CQ2-CORE-14) are estimates.
- The `.bin`-only reload gap (CQ2-ASSET-13) is derived from the code and documented, not reproduced.

**Blind spots the lead assigned, and their outcome.**

- VRAM at 1440p and 50k: estimated about 1 GB with Sponza, inside 8 GB (CQ2-RRES-12).
- HLSL style and warnings: clean; DXC runs with `-WX` (CQ2-RLOOK-16).
- Swapchain recreation: sound today (CQ2-RFRAME-05).
- UserData: CQ2-CORE-13.
- Malformed-file recovery for skies and glTF: follows FD-06; one memory bound missing (CQ2-ASSET-14).
- 2D leftovers: only `OrthographicCamera.hpp` (CQ2-RRES-07).
- Determinism and worker count: not examined beyond GP-5's restart path; the `x64-asan` CI pass count and `/analyze` warnings in M8 code were not checked, by the panel or by the verification round.
- PDB growth (13.9 to 22-24 MB): suspected game PCH growth, not measured.

**Coverage gaps found by the completeness critic.** Method: every non-ThirdParty source, shader, CMake and Python file was listed with `git ls-files` and line counts and matched against the files the draft cites, crossed with `git diff --stat 1633f31 HEAD`.

- Vulkan bring-up files never cited (`VulkanPhysicalDevice.cpp`, `VulkanSwapchain.cpp`, `VulkanInstance.cpp`, `VulkanDevice.cpp`, `VulkanQueueFamilies.cpp`, `VulkanShaderModule.cpp`): now CQ2-RRES-13. `VulkanFrameTimeline.cpp` was sampled and is clean (the cheap counter read comes before the wait, and retirement has a fallback).
- Text asset formats never cited (`SoundEvent.cpp`, `InputBindingsFile.cpp`, the `ParseSidecar` part of `ContentIndex.cpp`): now CQ2-ASSET-15, CQ2-DATA-10 and CQ2-GP-10.
- Game-facing reference code (`SampleSystems.hpp`, the input use in `FreeFly.cpp`, `OrbitCamera.cpp`, `Demo.cpp`): now CQ2-GAME-11.
- Fixed-step and command plumbing (`FixedGameplayStep.hpp`, `SceneCommands.cpp`): now CQ2-CORE-14.
- Audio thread: `AudioMixer.cpp` `MixVoice`/`MixBlock` (`:103-182`) and `AudioVoices::Update` (`AudioVoices.cpp:211-287`) were sampled and are clean (two float divisions per sample per voice only while a ramp runs).
- Shaders never cited (`EnvironmentPass.hlsli`, `EnvironmentSpecular.frag`, `EnvironmentIrradiance.frag`, `EnvironmentSky.frag`, `Overlay.vert/.frag`, `Sprite.vert`, `Scatter.comp`, `SmaaEdges`/`SmaaWeights`, `ToneMap.vert`, `Unlit.frag`, `Normals.frag`): the environment shaders integrate only during a bake; `Overlay.vert` and `Overlay.frag` hand-copy `QuadOutput` (`Overlay.frag.hlsl:9-20` = `Overlay.vert.hlsl:82-94`), now in CQ2-RLOOK-10's site list; `Temporal.frag`'s 9-tap Catmull-Rom (0.29-0.32 ms) is within budget and not reported.
- New in M6B: `MeshTangents.cpp` was sampled and is clean (its MikkTSpace callbacks cannot throw; the rule 9 wording is noted in CQ2-GP-03's site list); `AssetCatalog.cpp` was not sampled.
- Platform: `Win32DirectoryWatch.cpp` is clean; its notifications carry no file names, the root cause of CQ2-CORE-06's full re-read. `InputBuffer.cpp` and `Win32Input.cpp` are clean. `Platform/Linux` and `Platform/Mac` are out of scope.
- Public game-PCH headers never cited as files (`Registry.hpp`, `GameSystems.hpp`, `InputMap.hpp`, `InputStream.hpp`, `SceneAccess.hpp`, `SceneCommands.hpp`): `View::Each` (`Registry.hpp:363-428`) was sampled and matches the M1 design.
- Build and scripts never cited (`RavenGameModule.cmake`, `RavenAudio.cmake`, `RavenBuildEnvironment.cmake`, `UpdateIcu.cmake`, `Compare-Captures.py`, `MakeGradingTable.py`, `Windows3DHighRefresh.py`): `RavenGameModule.cmake`'s ALL target is CQ2-BLD-03; `FetchTestModels.py`'s pinned, checked downloads are listed in section 3.
- Tests never cited (`RegistryTests.cpp`, `PhysicsBenchmark.cpp`, `InputMappingTests.cpp`, `FixedStepTests.cpp`, `UserDataTests.cpp`, `AudioVoicesTests.cpp`): no test reads a sidecar, which is why CQ2-ASSET-15 went unnoticed; its cases ride `ModelIdentityTests`.
- Arena sources never cited (`Bindings.cpp`, `PauseMenu.cpp`, `ArenaUi.cpp`, `Craft.cpp`, `Drones.cpp`, `Hud.cpp`, `Cells.cpp`): acceptable, since Arena is judged only as the harness; it is, however, the only game that shows axis actions (CQ2-GAME-11).

**Out of scope.**

- `ThirdParty/**`: never edited; only Raven's settings and seams were reviewed.
- macOS and Linux porting, M4 work and Linux CI (CQ-BLD-10 stays deferred; CQ-VK-09's Windows bootstrap code is now open, scheduled with M4, and its enumerate part rides CQ2-RRES-13; `linux.yml` is not touched).
- 2D work of any kind.
- Arena's game quality and feel; Arena was judged only as the determinism and measurement harness (its tuning items from CQ-GAME-07 were dropped).
- Architecture findings (`AA2-*`), referenced only as overlaps.
