# M8 — Visual quality: design note

Status: **decided 2026-11-30** (owner decisions V-A to V-G; T1–T18 delegated, confirmed at the joint review on 2026-12-06). **Built and accepted in the joint review on 2026-12-06.** Decisions: V-A (b), the modern standard; V-B (a), 60 FPS at high quality; V-C (d), TAA with an SMAA setting; V-D: no look workflow now (with the editor), real-world units; V-E (b), glTF import and public test assets; V-F as recommended; V-G (a), built directly with one joint review.

The owner asked for visual improvement next: shadows and better visuals overall, compared with engines whose look is "beautifully controlled". This note plans one milestone, M8. It takes the renderer from today's flat, single-pass look to a modern, physically based look that designers control from one place, without giving up the engine's two strengths: 50,000 GPU-driven objects on the minimum-spec laptop, and live reload of everything.

The direction is already decided (ROADMAP planning decision 17, [FD-26](RenderingContentDesign.md#fd-26--lighting-in-v1)): physically based materials plus global illumination, reached through directional shadows first. M6B kept that path open: four texture slots that fit the PBR set, a lighting function behind `RavenApplyLighting` in `Raven/Material.hlsli`, and tangents planned to join the vertex with PBR. M8 builds that path up to global illumination, which stays the step after M8 (section 9).

Windows is the head platform (planning decision 21); macOS and Linux follow through the platform interfaces. Nothing here is platform-specific beyond Vulkan 1.2, which MoltenVK covers.

## 1. What exists (checked 2026-11-30)

- **One pass, straight to the screen.** `VulkanClearPass::Record` begins one dynamic-rendering pass on the swapchain image (`B8G8R8A8_SRGB`, hardware sRGB encoding) with a 32-bit depth buffer, one sample per pixel. Inside it: lit indirect draws, sprites, blended sprites, debug lines, the UI overlay. No image is rendered offscreen; depth is not kept after the pass.
- **Lighting:** Lambert diffuse from one sun plus a flat ambient color: `albedo * (ambient + sunColor * max(dot(N, L), 0))`. No specular highlight, no shadow, no sky. Light comes from the first `LightingComponent` through the frame uniform.
- **Materials:** a 64-byte GPU record with a base color, four bindless texture slots (only base color is used by the engine shader), per-slot samplers and up to sixteen `float4` values for material shaders. Textures are RGBA8, sRGB or linear by sidecar, with GPU mips. Anisotropic filtering is off.
- **Vertices:** 44 bytes (position, color, normal, UV); no tangent.
- **GPU-driven path:** 128-byte object records, frustum culling of one view into fixed-count indirect commands. Visible lists and commands are single per-world buffers: the per-view split that FD-25 asked for is not in the code yet.
- **Cost today:** about 2.5–3.0 ms of GPU time per frame for the 50k benchmark at the laptop's native 2560 × 1440, at 165 FPS ([ReleaseDesign.md](ReleaseDesign.md#r8--exit-check-2026-11-28)). Three GPU timestamps per frame (start, after culling, end).
- **Iteration:** every engine shader and every material shader reloads live, checked against the C++ layouts (`ShaderInterface`). F7 cycles shaded, unlit, normals and wireframe views.
- **Image checks:** six scenes compared against reference captures within 2/255 per channel. Any lighting change moves most pixels, so each step that changes the look rebaselines them deliberately, as B4 did.

## 2. What "beautifully controlled" takes

A modern look comes from a handful of parts that only work well together. Each is listed with what it changes on screen.

| Part | What players see | Today |
| --- | --- | --- |
| Directional shadows | Objects sit on the ground; shapes read clearly; time of day becomes possible | None |
| Physically based materials (PBR) | Metal looks like metal, plastic like plastic; highlights and reflections that respond to light and view | Diffuse only |
| Normal maps and tangents | Surface detail (seams, scratches, bricks) without extra geometry | None |
| Sky and image-based lighting (IBL) | Ambient light and reflections that come from the sky, so objects belong to their environment | One flat ambient color |
| HDR rendering, exposure and tone mapping | Bright sun and dark shade in one image without washing out; a film-like, controlled color response | 8-bit, straight to screen |
| Ambient occlusion | Contact shading in corners and under objects | None |
| Bloom | Bright lights and highlights glow softly | None |
| Fog and atmosphere | Depth and distance; mood | None |
| Anti-aliasing | Clean edges; no shimmering on thin or shiny details | None |
| One "look" per scene | Designers set exposure, color, fog, bloom and sky in one place and see it live | Light component only (the workflow comes with the editor, V-D) |

### How other engines do it

| Engine | Lighting model | Shadows | Global illumination | Anti-aliasing | Look control |
| --- | --- | --- | --- | --- | --- |
| Unreal 5 | PBR, deferred | Virtual shadow maps | Lumen (software and hardware ray tracing) | TSR (temporal upscaling) | Post-process volumes; physical camera |
| Unity URP | PBR, forward or Forward+ | Cascaded shadow maps | Baked lightmaps, probes | FXAA, SMAA, TAA, MSAA | Volume profiles |
| Godot 4 | PBR, Forward+ | Cascaded shadow maps | SDFGI, VoxelGI, baked lightmaps | MSAA, FXAA, TAA | Environment resource (tone map, glow, fog, adjustments) |
| Bevy | PBR, forward | Cascaded shadow maps | Light probes, experimental solari | MSAA, FXAA, SMAA, TAA | Camera components (tone mapping, bloom, exposure) |

The shared core of Unity URP, Godot 4 and Bevy is the same: physically based materials in the glTF metallic-roughness model, cascaded sun shadows, sky-based ambient light and reflections, HDR with a filmic tone mapper, screen-space ambient occlusion, bloom, fog, anti-aliasing, and one per-scene resource that controls the look. Unreal adds film-grade features (virtual shadows, Lumen, temporal upscaling) at a cost the minimum-spec laptop cannot carry at 50k objects. **M8 targets that shared core**, built so that global illumination and temporal upscaling can follow without rework.

## 3. Target genres: RTS and RPG

The owner's target genres for Raven are RTS and RPG (2026-11-30). No such game is being built now: M8 stays a general renderer milestone with engine samples only, but what those genres need sets its priorities:

| Need | RTS | RPG | Effect on M8 (general engine features) |
| --- | --- | --- | --- |
| Camera | High and tilted, over a wide area | Third person, close to the ground, and indoors | Shadow cascades tuned for both: a wide middle range from above, sharp detail near a close camera |
| Many objects | Hundreds to thousands of units and buildings | Crowds, props, foliage | GPU culling per shadow cascade (T8) keeps every object casting a shadow |
| Many lights | Explosions, spells, night battles | Torches, lamps, interiors, spells | Point and spot lights move into M8 (V-F), clustered so hundreds stay affordable |
| Time of day | Day and night maps | Day and night cycle | The procedural sky updates sun, sky light and reflections as the sun moves (T9) |
| Readability | Selection circles, health bars, fog of war, unit outlines | Interaction highlights, ground markers | Decals and outlines as general features (V-F); a screen mask hook a game fills for fog of war |
| Ground | Large terrain | Large terrain | Not a renderer-effects feature: terrain is its own milestone after M8, built on M8's materials and shadows |
| Characters | Animated units | Animated characters | Skeletal animation is not in v1 (decision 10); both genres need it, so it is the main candidate after M8 |

Frame rate matters differently than in an action game: strategy and role-playing games are usually played at 60 FPS, so image quality takes priority over very high frame rates (V-B). The showcase scenes (V0) are engine samples that put these situations on screen, not game content.

## 4. Constraints

- **The minimum-spec laptop** (i7-12700H, RTX 3070 Ti Laptop GPU) must meet every target, at its native 2560 × 1440.
- **Scale stays:** the 50k benchmark keeps working, culled on the GPU, including into shadow views.
- **Live iteration stays:** every new shader, the scene's lighting and camera settings and the sky reload while the game runs, with last-good recovery.
- **No throwaway:** each step builds a part that later steps keep. Global illumination (next) and temporal upscaling must slot in without replacing M8's parts.
- **Third-party code is never edited.** A new library comes in as a byte-identical upstream copy with its settings in `cmake/Raven<Lib>.cmake`, a swap script, and access only through Raven's own seam.
- **Threads and processes are studied** for each part (section 7).

## 5. Owner decisions

These change what players or designers see, the scope, or what is downloaded. They are brought one at a time.

**V-A decided 2026-11-30 (owner): (b), the modern standard.**

**V-B decided 2026-11-30 (owner): (a), 60 FPS at high quality and about 120 FPS at medium.** Standing rule from the owner: 60 FPS on the minimum-spec laptop is always the minimum, unless a specific reason is given and accepted.

**V-C decided 2026-11-30 (owner): (d), TAA by default, with SMAA as a player setting.**

**V-D decided 2026-11-30 (owner):** "About the lookdev, do not consider now. It should be considered with editor. Unit should follow real world unit." M8 builds no look-development workflow: no look asset and no blending volumes. Its settings stay plain scene components, like today's `LightingComponent` (option (a)), so they reload with the scene and an editor can author them later without a format change; the look workflow (a shared look asset, blending volumes, presets) is designed together with the editor. Every value uses real-world units (option (i)): illuminance in lux, luminous power in lumens, exposure in EV, color temperature in kelvin.

**V-E decided 2026-11-30 (owner): (b), glTF 2.0 import through cgltf (vendored unmodified) plus public test assets** (Khronos glTF sample models, Poly Haven HDR skies). Each download is asked for separately, with its source and size, and each asset's license is recorded beside it. FBX import stays as it is.

**V-F decided 2026-11-30 (owner): the recommended split.** Everything listed below as in M8 is built in M8; the later items wait for their triggers.

**V-G decided 2026-11-30 (owner): (a).** All of M8 is built directly, step by step, each step verified before the next, with one joint review at the end and no review in between; nothing is pushed without the owner's approval. Each download still waits for the owner's yes.

### V-A — The visual target

| Option | What it means | Strengths | Costs |
| --- | --- | --- | --- |
| (a) Clean stylized | Better shading, shadows and tone mapping on today's simple materials | Least work; fits simple-shape games | Does not reach "modern"; PBR comes later anyway (decision 17) |
| (b) **Modern standard (recommended)** | The shared core of Unity URP, Godot 4 and Bevy (section 2) | Matches what players expect from current games; standard assets (glTF, Blender, Substance) look right; keeps the GI path | The full milestone of work |
| (c) High-end realistic | (b) plus ray-traced shadows and reflections or real-time GI now | Closest to Unreal | Ray tracing excludes macOS and older GPUs; 50k at native resolution is out of reach on the laptop; much larger scope |

### V-B — The frame-rate target on the minimum-spec laptop

This sets the GPU budget for everything in M8, at 2560 × 1440.

| Option | GPU budget per frame | Strengths | Costs |
| --- | --- | --- | --- |
| (a) **60 FPS at high quality, about 120 FPS at medium (recommended for the target genres)** | 16.6 ms at high; 8.3 ms at medium | Every effect at full quality, the usual target for strategy and role-playing games; players who want more frames choose medium | High quality is not 120 FPS on the laptop |
| (b) 120 FPS for typical scenes, 60 FPS for the 50k benchmark | 8.3 ms typical; 16.6 ms at 50k | Smooth for fast action games | Effects at high quality must fit 8.3 ms, so shadows and AO lose detail |
| (c) 165 FPS everywhere | 6 ms | Matches today's speed | Little room: shadows and post effects at reduced quality |

### V-C — Anti-aliasing

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) MSAA 4× | Sharp, stable geometry edges; no smearing | Does not fix shimmer on shiny or thin details; about 4× the color and depth memory; costly at 1440p with HDR; does not lead to upscaling |
| (b) FXAA or SMAA (one-frame post filter) | Cheap; no motion data needed | Softens the whole image; weak on moving details |
| (c) **TAA, temporal anti-aliasing (recommended)** | Cleans edges and shiny-detail shimmer; also smooths shadows and AO; the base for later upscaling (FSR, DLSS, a render scale) that buys back GPU time | Needs motion vectors (previous transforms for 50k objects) and camera jitter; can ghost or blur if tuned badly, so a sharpening pass and careful rejection come with it |
| (d) TAA plus SMAA as a fallback setting | Players who dislike temporal blur can switch | A second path to keep working |

### V-D — How designers control the look

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) Settings on components, as today's `LightingComponent` | Simple; already exists | Spread over entities; hard to share a look between scenes |
| (b) A per-scene look asset, `.ravenlook`: sun, sky, exposure, tone mapping, color grading, fog, bloom and AO strength, hot-reloaded and shared by scenes; components keep only what moves (the sun's direction for time of day) | One place to set and compare the look; reloads live; scenes share a look; like Godot's Environment and Unity's Volume profile | A new asset kind |
| (c) (b) plus local volumes that blend looks by camera position | Interiors and exteriors each get their own look | Blending and volumes; an editor helps more than text |

And the units designers type, inside the same decision:

| Option | Strengths | Costs |
| --- | --- | --- |
| (i) **Physical units (chosen):** sun in lux, exposure in EV, light colors as temperature in kelvin, with named presets ("noon", "overcast", "sunset") | Values from photography and other engines carry over; IBL and future GI stay consistent | Unfamiliar numbers (100,000 lux for sun); presets hide that |
| (ii) Artist units: brightness from 0 to 10, exposure as a multiplier | Familiar | Lights and sky drift out of balance; GI later needs a rework |

### V-E — Test content and the glTF format

A physically based renderer can only be judged with physically based assets. Today Raven imports FBX, whose PBR material data differs between tools.

| Option | Strengths | Costs |
| --- | --- | --- |
| (a) FBX only, own test assets | No new dependency | Few PBR test assets; FBX PBR materials need per-tool guessing |
| (b) **Add glTF 2.0 import (chosen)**, through cgltf (MIT license, one header, vendored unmodified), plus free public test assets: Khronos glTF sample models (free; each model lists its license, mostly CC-BY 4.0 or CC0) and Poly Haven HDR skies (CC0) | glTF is the PBR standard that Blender, Substance and Sketchfab export; its sample models are how other engines check their PBR; real skies show IBL properly | A new importer; downloads, each asked for separately with its size |
| (c) (b) without downloads: only assets made in Blender here | No downloads | Slow to make; less proof |

### V-F — Scope of M8

**Recommended in M8:** HDR target and tone mapping, PBR materials with normal maps, cascaded sun shadows, sky and IBL with time of day, many point and spot lights (clustered forward, a few of them shadowed), ambient occlusion, bloom, height fog, anti-aliasing (V-C), decals and outlines, a screen mask hook for game effects such as fog of war, lighting and camera settings as scene components in real-world units (V-D), debug views for each part, quality settings (low, medium, high) for players.

**Recommended after M8, each with a trigger:**

| Feature | Trigger |
| --- | --- |
| Global illumination (light bouncing between surfaces), starting with probe-based GI (DDGI-style) | M8 accepted; it reuses the sky, shadows and HDR |
| Look-development workflow: a shared look asset, blending volumes, presets (V-D) | Designed with the editor |
| Skeletal animation (not in v1, decision 10) | Both target genres need animated units and characters; the main candidate after M8 |
| Terrain (heightmap, texture layers, foliage) | Both target genres need large ground; built on M8's materials and shadows |
| Screen-space reflections | Wet or polished floors become a target |
| Volumetric light shafts | A game's look calls for them |
| Temporal upscaling (FSR 2/3 or a render scale) | GPU budget pressure, or a weaker minimum spec |
| Block-compressed textures (BC7, BC5) | Texture memory or load time shows (O5's cook trigger) |

### V-G — Build mode

As for M5, M6B and M7: (a) **build all of M8 directly, step by step, with one joint review at the end; push only on approval (recommended)**; (b) a review after each step.

## 6. Delegated technical choices (recorded for confirmation)

Judged by business alignment and expandability, as delegated.

| # | Choice | Why |
| --- | --- | --- |
| T1 | **Stay forward** (Forward+ ready), with a depth prepass, rather than deferred. | Transparent and opaque objects shade the same way; MSAA stays possible; the laptop's bandwidth is spared; many lights later come by clustering (Godot 4, Unity URP Forward+, Doom). |
| T2 | **A small render graph** in `Private/Renderer`: passes declare the images they read and write; the graph orders passes, places barriers, aliases transient images and times each pass on the GPU. | M8 brings about ten passes, past FD-25's "about four" point. Correct transitions by construction; GI, upscaling and editor viewports add passes without rewiring. |
| T3 | **The per-view split** (FD-25): per-world GPU state (objects, materials, meshes) separated from per-view state (visible list, commands, frustum). The cull shader runs once per view: the camera plus each shadow cascade. | Shadows need four extra views; future editor viewports and reflection probes reuse it. |
| T4 | **HDR target** `R16G16B16A16_SFLOAT`; the swapchain receives the tone-mapped image from a final pass, and the UI draws after it in display space. | The standard; the UI keeps its exact colors. |
| T5 | **Reverse-Z depth** (near = 1, far = 0) with a 32-bit float buffer. | Far better depth precision for large outdoor scenes and shadows; cheapest to switch now, before more passes depend on it. |
| T6 | **PBR model:** glTF metallic-roughness: base color, normal, packed occlusion-roughness-metallic, emissive, in today's four slots. GGX specular with Smith visibility and Schlick Fresnel, energy compensation for rough metals. | The glTF standard maps one to one; the slots were reserved for exactly this in M6B. |
| T7 | **Tangents** in the vertex (44 → 60 bytes with a `float4` tangent), generated with MikkTSpace (zlib license, vendored unmodified) when a mesh has none. | Normal maps baked in Blender or Substance only look right with MikkTSpace tangents. |
| T8 | **Cascaded shadow maps:** four cascades in one 4096 × 4096 depth atlas at high quality, texel-snapped so they do not shimmer, culled on the GPU per cascade, filtered with PCF, with a cascade debug view. | The standard in Unity, Godot and Bevy; GPU culling keeps 50k objects affordable in four extra views. |
| T9 | **IBL** precomputed on the GPU when a sky loads: a prefiltered specular cube map, diffuse light as spherical harmonics, and a BRDF lookup table made once. Skies are HDR images (`.hdr`, decoded by the vendored stb_image with its HDR switch set in Raven's own `Image.cpp`) or a procedural sky. | No offline step; a sky edit reloads in about a second. |
| T10 | **Ambient occlusion:** GTAO at half resolution with a depth-aware blur. | Better than plain SSAO at the same cost; feeds the later GI. |
| T11 | **Bloom:** a physically based downsample and upsample chain (Call of Duty style) on the HDR image. | Energy-preserving; no threshold artifacts. |
| T12 | **Tone mapping:** AgX as the default, with Khronos PBR Neutral and ACES selectable on the camera's settings component; exposure manual in EV, or automatic from a GPU luminance histogram. | AgX keeps bright colors from turning to flat white or neon (Blender's default since 4.0); Neutral keeps product colors true. |
| T13 | **Anisotropic filtering** 16× on both samplers. | Sharp floors at grazing angles, almost free. |
| T14 | **Debug views** added to F7: shadows and cascades, AO only, roughness, metallic, normals in world space, overdraw. GPU time per pass on screen. | Each part is checked and tuned live. |
| T16 | **Clustered forward lights:** lights and decals binned into a 3D grid over the view (screen tiles by depth slices) by compute; each pixel reads only its cluster's lights. Shadowed local lights use a shared shadow atlas, a small number per frame. | Hundreds of lights at a fixed cost per pixel (Doom 2016, Godot 4, Unity Forward+); decals reuse the same lists. |
| T17 | **Decals** in the clustered lists, blended in the material lighting; **outlines** from an object ID image and an edge pass. | No deferred G-buffer needed; selection and highlight work for any game. |
| T18 | **SMAA** from the reference implementation (Jimenez et al., MIT license: shader and precomputed area and search textures), vendored unmodified in `ThirdParty/smaa` with `cmake/RavenSmaa.cmake`; Raven compiles it with DXC and binds it through its own pass. | The published, tuned version; no reimplementation to maintain. |
| T15 | **Quality settings** low, medium, high (shadow resolution and distance, AO resolution, bloom steps), stored in the player's profile. | Players on weaker machines keep the game smooth. |

## 7. Step order

Each step ends with its check and the captures rebaselined deliberately when the look changes.

1. **V0 — Measure.** Per-pass GPU timestamps; showcase scenes in Samples as the visual reference: a wide view from a high, tilted camera over many simple units and buildings at sunset, and a torch-lit interior opening onto a night courtyard with metal, wood and cloth; today's numbers at 2560 × 1440.
2. **V1 — Frame foundation.** Render graph (T2), HDR target and final tone-map pass (T4, neutral until V5), reverse-Z (T5), the per-view split (T3), anisotropic filtering (T13). The look is unchanged except for the tone mapper.
3. **V2 — PBR materials.** Tangents (T7), the GGX model (T6), material file version 2 with metallic, roughness, normal, occlusion and emissive; glTF import if V-E chooses it; FBX PBR mapping where its data allows.
4. **V3 — Sun shadows.** Cascaded shadow maps with per-cascade GPU culling (T8), filtering, debug view.
5. **V4 — Sky and IBL.** HDR and procedural skies, the precomputed maps (T9), the sky drawn behind the scene; the flat ambient color becomes a fallback.
6. **V5 — Exposure, tone mapping and color.** Scene components in real-world units (V-D): the sun in lux and kelvin, the sky, and camera settings for exposure in EV (manual and automatic), tone mappers (T12), and color adjustments (contrast, saturation, white balance, an optional grading LUT).
7. **V6 — Local lights.** Point and spot lights clustered by screen tile and depth (T16), a few with shadows, and light components with physical units.
8. **V7 — Ambient occlusion and fog.** GTAO (T10) and height fog with sun scattering.
9. **V8 — Bloom, decals and outlines.** Bloom (T11); decals projected into the clustered lists (T17); outlines from an object ID pass; the screen mask hook.
10. **V9 — Anti-aliasing.** TAA (V-C): motion vectors from previous transforms kept by the render world, camera jitter, history rejection and a sharpening slider. SMAA as the player's alternative (T18).
11. **V10 — Quality settings and exit check.** (T15), every measurement, the captures, both showcase scenes, and the 50k benchmark.

## 8. Threads and processes

- **CPU:** recording stays on one thread: the GPU-driven path records a few dozen commands per pass, about 0.1 ms. The render graph is built once and changes only when settings change. The per-view cull is GPU work. Recording per pass on the job system becomes worthwhile only with editor viewports; the graph keeps passes independent so it can be added then.
- **GPU:** ambient occlusion, bloom and the luminance histogram are compute passes. Running them on an async compute queue beside the shadow pass is the measured option in V10: it can hide 0.5–1 ms, but the gain depends on the driver, so it is only kept if it measures.
- **Loading:** IBL precomputation is GPU work at sky load; glTF and texture decoding run on the job system's background priority, as today's assets do.
- **Processes:** none needed; shader compilation already runs DXC out of process.

## 9. Budgets and exit checklist (Windows, minimum-spec laptop, 2560 × 1440)

Budgets follow V-B; with the recommended (a):

| Measure | Budget |
| --- | --- |
| Showcase scenes, high quality | GPU ≤ 16.6 ms on slow frames (p95), 60 FPS |
| Showcase scenes, medium quality | GPU ≤ 8.3 ms on slow frames (p95), 120 FPS |
| 50k benchmark, every effect on, high quality | GPU ≤ 16.6 ms on slow frames (p95), 60 FPS |
| 256 point and spot lights in view, 8 of them shadowed | Within the scene budgets above |
| 50k benchmark, every object moving, CPU preparation | ≤ 3.5 ms on slow frames (p95), and no regression against M7 (2.59–2.65 ms); the one CPU budget every record below points to (CQ2-RFRAME-04 step 1) |
| Shadows (four cascades) | ≤ 2.0 ms at 50k |
| AO, bloom, tone mapping and AA together | ≤ 2.0 ms |
| A lighting, camera or sky edit | Visible within 1 s while running |

Exit checklist:

- [x] Both showcase scenes show shadows, PBR materials with normal maps, the sky with IBL, AO, bloom, fog, tone mapping and anti-aliasing, within budget. *V10 exit check ([record](#v10--exit-check-2026-12-06)).*
- [x] glTF sample models (if V-E) match their published reference renders in look. *Checked at the joint review (item 7): the core materials match; Toy Car's clearcoat, sheen and transmission are not drawn, as planned.*
- [x] The 50k benchmark within budget, with no CPU regression. *V10 exit check.*
- [x] Every new shader, the scene's lighting and camera components and skies reload live with last-good recovery. *V10 exit check: all 50 shader files; the outline shader's reload fixed.*
- [x] Each part has a debug view; GPU time per pass is visible. *V10 step 4.*
- [x] Debug validation clean; the captures rebaselined, with the new reference images reviewed by the owner. *Validation clean and captures rebaselined in the V10 exit check; rebaselined again and accepted by the owner at the joint review (`m8-v10-reference-2`).*
- [x] Quality settings switch at runtime and are saved. *Built in V10 step 3 ([record](#v10--quality-settings-2026-12-05)); all three tiers measured again at the exit check.*
- [x] Docs: a lighting guide for designers (real-world units, typical values, the components). *V10 step 6, [LightingGuide.md](LightingGuide.md).*

## 10. After M8: global illumination

The next step builds on M8's parts: probe-based GI (DDGI-style irradiance probes updated by compute, ray-traced in software against a simplified scene or with hardware ray queries where present) reuses the shadows, the sky, HDR and the per-view split. The decision comes after M8 is accepted.

## 11. Implementation record

### V0 — Showcase scenes and today's numbers (2026-11-30)

- **Showcase scenes** in Samples, generated by `SamplesTool create-overlook` and `create-hall` and listed after Physics in the F4 order. Both use the sample cube and sphere only, so they are engine samples, not game content:
  - **Overlook** (`Levels/Overlook.ravenscene`): a 240 m field from a high camera tilted 41° down, two bases of houses, halls and towers, ten formations of 300 units, forest edges (about 4,000 objects), a low western sun.
  - **Hall** (`Levels/Hall.ravenscene`): a roofed 14 × 22 m hall with pillars, tables, benches, barrels and crates, a doorway onto a walled courtyard with a well, braziers and trees, moonlight and twelve torch markers waiting for local lights (V6).
- `SampleSceneBuilder::OmitDemoExtras` leaves out the transparency demo quads and the orbiting camera, so a showcase scene shows only what it authors.
- `scripts/Compare-Captures.py capture --scenes <names>` captures any Samples scene; `scripts/Benchmark-Windows3D.py showcase <label>` measures the showcase scenes at the display's native resolution with the `scale` mode's window placement.
- **Per-pass GPU timing moved to V1:** it belongs to the render graph (T2), so V0 adds none to the current single pass, which V1 replaces.
- **Today's look** (`out/captures/m8-v0`, 1280 × 720): Overlook's sunset reads as flat midday and nothing casts a shadow; in Hall the moonlight passes through the roof onto the floor, the ceiling is black and the sky beyond the door is the flat clear color. These are the problems M8 addresses.
- **Today's numbers** (Release, 2560 × 1440, FIFO at 165 Hz, three runs of 4 s each): Overlook 165 FPS, GPU 0.63–0.64 ms typical frame (p50) and 0.65–0.66 ms slow frames (p95), CPU preparation 0.36–0.52 ms p95; Hall 165 FPS, GPU 0.28–0.29 ms p50 and 0.29–0.30 ms p95, CPU preparation 0.14–0.16 ms p95. The 16.6 ms budget (V-B) leaves about 16 ms of GPU time for M8's effects in both scenes.

### V1 — Frame foundation (2026-11-30)

Built in three increments, each built in Debug and Release and checked against the reference captures before the next.

- **Reverse-Z and anisotropic filtering (T5, T13).** `PerspectiveVulkanRH` and `OrthographicVulkanRH` (public `Raven/Renderer/CameraView.hpp`) map the near plane to depth 1 and the far plane to 0. The depth clear is 0, fill and sprite pipelines test `GREATER`, lines and debug lines `GREATER_OR_EQUAL`, and the wireframe depth bias is positive. `ScreenPointToRay` finds the near plane where clip Z equals clip W, which holds for either direction. Frustum extraction needed no change: it tests 0 ≤ z ≤ w, which both directions satisfy. Both samplers filter anisotropically up to 16× when the device has `samplerAnisotropy` (`VulkanPhysicalDevice::MaxAnisotropy`). *Checked:* Collection, the one reference scene without textures, stayed pixel-identical. The other five changed only on textured surfaces seen at grazing angles (the floor's front face, the textured sphere's rim), which is anisotropic filtering's purpose. These captures (`out/captures/m8-v1-revz`) became the reference for the next two increments.
- **The render graph and the HDR target (T2, T4).** `VulkanRenderGraph` (`Private/Renderer/Vulkan`) holds the frame as ordered passes:
  - **Declarations:** each pass declares its color and depth attachments and the images it reads through the bindless array.
  - **What the graph does:** it creates each image once per frame slot (dedicated VMA blocks), begins and ends dynamic rendering, and derives every layout, stage and access mask. Its barriers cover passes and frames, and it discards contents a clear overwrites.
  - **Depth storage:** a depth attachment is stored only when a later pass uses it.
  - **Timing:** it times every pass boundary with one query pool.
  - **Bindless:** sampled images get engine elements through `VulkanTextureDescriptors::BindView`.

  `VulkanClearPass` became `VulkanFrameRenderer`, with three passes:
  - **Prepare:** GPU-scene uploads, scatter, culling, the visible-count readback and texture-region uploads.
  - **Scene:** lit meshes, sprites and debug lines into an `R16G16B16A16_SFLOAT` image with a D32 depth.
  - **Output:** `ToneMap.vert`/`ToneMap.frag`, a full-screen triangle that reads the HDR image and writes the swapchain image, clipping at 1 as the 8-bit target did until V5, and encoding sRGB itself for a UNORM swapchain. The 2D overlay follows in display space on the swapchain image.

  Other changes:
  - **Live reload:** the tone-map programs reload in their own group, checked against their interfaces.
  - **Frame trace:** the per-pass GPU times go to `FrameMetrics::GpuPasses` and the frame trace's `gpu_pass_<n>_ns` columns, in the order the log prints at startup ("Render graph passes: Prepare, Scene, Output"). `gpu_ns` is the time from the frame's first timestamp to its last, and `gpu_cull_ns` is the Prepare pass. A later frame delivers the times: `gpu_frame_ns` is the start of the frame they belong to, and 0 means the row has no result. A pass the driver gave no time for is `nan`, and the next timed pass includes its time.
  - **Removed:** `VulkanDepthAttachment`, since the graph creates depth images.

  *Checked:* the six captures pass against `m8-v1-revz`; differing pixels are off by at most 1/255, which is the 16-bit HDR image's rounding.
- **The per-view split (T3, FD-25).** `VulkanGpuScene` keeps the world's buffers (objects, materials, values, the mesh table, command templates) shared. Each view has its own visible list, indirect commands and descriptor sets (`ReserveViews`, `CullView`).
  - **Prepare:** `RecordPrepare` takes the views to cull. It copies the templates into each view's commands, then dispatches the cull once per view between one pair of barriers.
  - **Drawing:** `RecordDraw` takes the view to draw.
  - **The camera:** view 0 alone draws blended sprites and reports the visible count.
  - **Today:** only the camera is culled; V3 adds the shadow cascades.

  *Checked:* the six captures are pixel-identical to the render-graph increment.
- **After all three increments:**
  - **Builds and tests:** Debug and Release build with no warnings, the eight CPU tests and the GPU test pass, and Debug runs of Gallery, Puzzle and Overlook log no validation message.
  - **Live check:** the Debug live check passes: picking through the reverse-Z ray, shader, material, scene and game-code reloads, and every deliberate rejection, with no validation message.
- **Numbers** (Release, 2560 × 1440, FIFO at 165 Hz, three runs each, same-day settle as M7):

  | Case | GPU typical (p50) | CPU preparation typical / slow (p50 / p95) | M7 |
  | --- | --- | --- | --- |
  | 50k, every object moving | 3.00–3.02 ms (Prepare 0.63–0.65, Scene 2.32, Output 0.05) | 2.18–2.21 / 2.45–2.53 ms | GPU 2.95; CPU 2.18–2.28 / 2.59–2.65 |
  | 50k, one in five moving | 2.52 ms | 1.29–1.38 / 1.56–1.65 ms | GPU 2.48–2.50; CPU 1.35–1.37 / 1.60–1.65 |
  | Overlook | 0.66–0.67 ms | p95 0.38–0.57 ms | V0: 0.63–0.64 |
  | Hall | 0.34 ms | p95 0.14–0.16 ms | V0: 0.28–0.29 |

  The Output pass adds about 0.05 ms of GPU time; the CPU is unchanged, and every case still runs at 165 FPS.

### V2 — Physically based materials (2026-11-30)

- **Downloads** (owner approval, 2026-11-30, each with its source and size):
  - **cgltf 1.15** and **MikkTSpace** (commit `3e895b49d05e`), vendored unmodified in `ThirdParty/cgltf` and `ThirdParty/MikkTSpace`. Each has a manifest, a README, an update script and its settings in `cmake/RavenCgltf.cmake` or `cmake/RavenMikkTSpace.cmake`; their licenses are staged for players.
  - **Five Poly Haven texture sets** (CC0, 1K JPEG, 13 MB) in `Games/Samples/Content/Textures/Showcase`.
  - **Four Khronos glTF test models** (Metal-Rough Spheres, Sponza, Flight Helmet, Toy Car; 118 MB), fetched into the ignored `Games/Samples/Content/External/Khronos` by `scripts/FetchTestModels.py`. The script pins one commit, checks every file against its git blob ID, and writes the models' and images' sidecars with path-derived IDs; with `--tool` it also imports the models.
  - **Left out:** the Damaged Helmet, whose license also lists a non-commercial option.
- **Sequencing change (delegated):** real-world light units and manual exposure moved here from V5. Emissive materials need cd/m² and exposure to be meaningful, and building materials on unitless light first would have meant redoing them. Automatic exposure, tone curves and color grading stay in V5.
- **Light units (V-D):**
  - **Sun and sky:** `LightingComponent` sets the sun's direction, illuminance in lux and color temperature in kelvin, and the sky's luminance in cd/m² and temperature. The kelvin-to-color fit and `ExposureFromEv100` are in public `Raven/Renderer/LightUnits.hpp`.
  - **Exposure:** `CameraComponent::ExposureEv100` (default 15).
  - **Frame uniform:** it carries sun illuminance, sky luminance and the exposure factor, and is now 224 bytes.
  - **Shading:** lit shading multiplies by exposure before writing the HDR image, so 16-bit values never overflow. Unlit materials draw their color as shown on screen.
  - **Scenes:** every generated scene was regenerated with real values. Perspective, Gallery and Assemblies had their light converted by hand to keep their brightness at EV 15.
- **Surfaces (T6, T7):**
  - **Vertex:** a tangent with its sign (`ColorVertex`, 60 bytes). FBX and glTF meshes without tangents get MikkTSpace tangents on the unwelded triangles before welding.
  - **Material record:** 112 bytes. It adds metallic, roughness, normal scale and occlusion strength, emissive color and luminance, a UV transform, and an alpha cutoff.
  - **Material files:** new settings `texture normal|orm|emissive [repeat|clamp]`, `metallic`, `roughness`, `normal-scale`, `occlusion-strength`, `emissive`, `emissive-luminance`, `uv-scale`, `uv-offset` and `alpha-cutoff`. Old files stay valid.
  - **Shader interface:** `Raven/Material.hlsli` is version 3 (`RavenGetSurface`, `RavenShade`, `RavenClipAlpha`), with GGX, height-correlated Smith visibility, Schlick Fresnel, Lambert diffuse, multiple-scattering compensation, and Karis's analytic environment BRDF for the sky until V4.
  - **Cut-out:** surfaces with an alpha cutoff draw with a cut-out variant of the lit pipeline (pipeline key `DrawBlendCutout`, specialization constant 0). Material shaders draw them opaque.
  - **Compatibility:** `RavenApplyLighting` keeps older material shaders working.
- **glTF import (V-E):** `Assets/GltfModel.cpp` reads `.gltf` and `.glb` through cgltf, with Raven reading every file. The details are in [AssetSystem.md](AssetSystem.md#gltf-models-and-jpeg-textures-2026-11-30):
  - **Geometry:** axes are converted, multi-primitive nodes are split into one part per primitive, and IDs are derived and stable.
  - **Materials:** each glTF material is written as a material file, with its embedded images extracted. glTF's relative emissive maps 1 to 1,000 cd/m².
  - **Code changes:** `FbxMesh` and `FbxNode` became the format-neutral `ModelMesh` and `ModelFileNode` (`Assets/ModelFile.hpp`). Textures accept JPEG, checked for completeness like PNG. Image, model and material importer versions are bumped to 2.
- **Showcase scenes:**
  - **Hall and Overlook:** they use 15 material files over the Poly Haven sets (`Content/Materials/Showcase`), tiled per surface; units and roofs are painted metal, mostly non-metallic, so team and roof colors read from above.
  - **New scenes:** **Materials** (the three small Khronos models on a stone floor in daylight) and **Sponza** (the atrium); both need the fetch script.
- **Checked:**
  - **Tests:** CPU tests 8/8 in Debug and Release, the GPU test 1/1; the Debug live check passes.
  - **Captures:** new reference captures (`out/captures/m8-v2-reference`) repeat exactly on a second capture. V2 changes every lit pixel, so V1's references no longer apply.
  - **Rendering:** Sponza renders upright with its materials and cut-out foliage; Flight Helmet and Toy Car are upright; Overlook and Hall show their stone, brick, wood, cloth and metal.
  - **Debug runs:** Gallery, Perspective, Hall and Overlook log no validation message or warning.
  - **Live check:** its two shader fixtures follow the new code (`RavenShade`, the exposure line).
  - **Measurements** (laptop, 2560 × 1440, three runs each, all at the display's 165 FPS):
    | Case | GPU typical (p50) | CPU preparation typical / slow frames (p50 / p95) | V1 GPU |
    |---|---|---|---|
    | 50k, every object moving | 3.39–3.40 ms | 2.34–2.43 / 2.67–2.75 ms | 3.00–3.02 ms |
    | 50k, one in five moving | 2.92–2.98 ms | 1.40–1.42 / 1.68–1.75 ms | 2.52 ms |
    | Overlook | 0.86 ms | 0.55–0.60 ms (p95) | 0.67 ms |
    | Hall | 0.81 ms | 0.16–0.18 ms (p95) | 0.34 ms |
    - **GPU:** physically based shading costs about 0.4 ms on 50k objects filling the screen. Hall rose most because its walls, floor and rugs now sample three textures each with normal maps.
    - **CPU:** 0.1–0.2 ms above V1, spread over the ECS and world-transform stages, which V2 did not touch; this is run-to-run variation on the laptop, not V2 work. Everything stays inside the CPU budget (section 9).
  - **Open for the joint review:** whether Metal-Rough Spheres matches Khronos's reference render needs the reference screenshots, which were not among the approved downloads.

### V3 — Sun shadows (2026-11-30)

- **Shadow map (T8):** one depth atlas of 4096 × 4096 per frame slot (64 MB each, in the scene's depth format), holding four cascades of 2048² in its quarters. The render graph gained images of a fixed size for it.
- **Cascades** (`Renderer/ShadowCascades.cpp`):
  - **Splits:** logarithmic and even splits blended 0.8 : 0.2, up to 150 m from the camera; the last tenth of each cascade fades into the next, and the last one into full light.
  - **Stability:** each cascade is a sphere around its slice of the view, so its size depends only on the projection; its centre snaps to the cascade's texel grid in the sun's fixed frame, so moving the camera moves the shadow in whole texels and nothing shimmers.
  - **Depth:** reverse-Z orthographic, with depth clamping where the device has it, so casters between the sun and the cascade clamp to its near plane; without it the near plane reaches 500 m toward the sun.
- **Fit to the drawn depth (delegated):** with splits from the camera's near plane, a high RTS camera spent three of four cascades on the air below it (in Overlook everything visible fell in the last cascade). A compute pass after Scene (`Depth range`, `DepthRange.comp.hlsl`) reduces the depth image to the nearest and farthest drawn depth; once the frame completes, later frames fit the cascades to that range, widened by a margin for its three-frame age and rounded to steps of 2^(1/4), so the split changes only when the view changes noticeably. This is the core of sample-distribution shadow maps (Lauritzen 2010) without its per-pixel partitioning. Unity, Godot and Bevy leave the split to a per-camera setting instead; the fit needs none. *(2026-12-25: they now follow the range of the last few seconds, since among moving units a single frame's range changed the split about 23 times a second; 2026-12-30: an end narrows only by two steps or more; [CrowdsDesign.md](CrowdsDesign.md#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25).)*
- **Casters:**
  - **Culling (T3, T8):** each cascade culls on the GPU as its own view (views 1 to 4). Casters are culled against the cascade's caster volume, its slice of the view stretched toward the sun, instead of its whole square: up to eleven planes, which the cull shader now reads from the frame's upload ring rather than push constants. This is Godot's method; on the 50k field it cut the shadow pass from 3.0 to 0.7 ms with no visible change.
  - **Drawing:** a depth-only pipeline with slope-scaled bias and its own position-only vertex program (`Shadow.vert.hlsl`), and a cut-out variant (`Shadow.frag.hlsl`) so foliage casts leaf-shaped shadows. Material shaders with a vertex offset cast with their own vertex program, so a waving shape casts a waving shadow. Sprites do not cast. Every lit pipeline layout carries the view index as a push constant.
- **Receiving:** `RavenSunShadow` in `Raven/Material.hlsli` (still version 3: only functions were added) offsets the position along the geometric normal by 1.5 to 3 texels, then filters 3 × 3 bilinear PCF with four gathers; `RavenShade` applies it to the sun's share only.
- **Debug view (T14):** F7 adds *shadow cascades*, the shaded view tinted red, green, blue and yellow per cascade, through a debug word in the frame uniform that later debug views reuse.
- **Frame uniform:** 560 bytes: the four cascade matrices, their ends, fade starts and texel sizes, the atlas element and cascade count, and the debug view.
- **Benchmark:** `Benchmark-Windows3D.py scale --layout field` lays the stress grid on a ground plane under a high, tilted camera, so most of its objects cast visible shadows; the default `wall` layout stays the M0–M7 comparison. The wall lies 316 m away, beyond the shadow's reach, so with the fit it draws no shadows at all.
- **Fixed in passing:** the GPU scene's blended-sprite sort held a reference to the planes of a temporary frustum.
- **Checked:**
  - **Tests:** CPU tests 8/8 and the GPU test 1/1 in Debug; Debug runs of Overlook, Hall, Materials and Sponza with validation and synchronization validation log no message, through every F7 view.
  - **Captures:** reference captures `out/captures/m8-v3-reference` repeat exactly. A first frame has no drawn depth yet, so those show the unfitted split; settled frames are in `out/m8-v3-shots`, each with its cascade view. The caster volume changed no pixel of Overlook.
  - **Live check:** passes. Its first final run stopped at the project reload: a content scan rewrote every glTF model's generated material files and embedded images even when nothing changed (a V2 defect), so the file watcher saw new saves and superseded the reload again and again. The import now writes only files whose contents differ and reports only when it wrote something (fixed with the owner's approval, 2026-11-30).
- **Measurements** (laptop, 2560 × 1440, three runs each):

  | Case | GPU typical (p50) | Passes: Prepare, Shadows, Scene, Depth range, Output | FPS | V2 GPU |
  | --- | --- | --- | --- | --- |
  | 50k field, every object moving (about 39,900 on screen) | 4.40–4.52 ms | 0.67, 0.67–0.69, 2.49–2.83, 0.04–0.05, 0.07 | 149–153 | — |
  | 50k wall, every object moving | 3.49–3.50 ms | 0.63, 0.01, 2.77, 0.04, 0.05 | 165 | 3.39–3.40 ms |
  | 50k wall, one in five moving | 2.97–3.03 ms | 0.18, 0.01, 2.70–2.75, 0.04, 0.05 | 165 | 2.92–2.98 ms |
  | Overlook | 1.79 ms | 0.02, 0.32, 1.29, 0.11, 0.06 | 165 | 0.86 ms |
  | Hall | 1.41–1.46 ms | 0.02, 0.06, 0.94, 0.32–0.37, 0.07 | 164–165 | 0.81 ms |

  - **Shadow budget (≤ 2.0 ms at 50k):** met. On the field, shadows cost 0.7 ms for the pass (slow frames 1.0 ms) plus the cascades' culling in Prepare. Before the caster volume, the same field took 3.0 ms.
  - **Depth range:** its cost is the GPU decompressing the scene's depth for reading, not the reduction: with the reduction emptied, Hall still took 0.32 ms. Ambient occlusion (V7) and anti-aliasing (V9) read the same depth, so they share that cost rather than add to it.
  - **CPU preparation:** unchanged against V2 (2.32–2.43 / 2.59–2.77 ms with every object moving).

### V9 — Anti-aliasing (2026-11-30)

- **Sequencing change (owner, 2026-11-30):** "anti aliasing is obviously needed", so V9 moved ahead of V4. TAA came first because it needs no download; SMAA followed once the owner approved the reference files ("Yes and test").
- **Jitter:** the camera moves by a sub-pixel offset each frame, eight positions of the Halton (2, 3) sequence, applied to the frame's view-projection only; picking, culling and the shadow cascades use the camera without it.
- **Motion vectors** (`SceneMotionFormat`, RG16F): the GPU scene keeps the previous frame's object records (`RAVEN_SCENE_PREVIOUS_OBJECTS`), copied on the GPU before each frame's upload overwrites them, or after it for a new world or buffer, which then shows no motion for one frame. The lit vertex program writes each vertex's previous clip position (location 9), and every scene fragment program writes the surface's screen motion as a second target. Material shaders keep returning only their color: the engine compiles them inside a wrapper that adds the motion (`CompileMaterialFragment`). Sprites and debug lines write 65504, which leaves their motion to the camera; blended sprites and wireframe lines write none.
- **Resolve** (`Temporal.frag.hlsl`, a `Temporal` pass between Depth range and Output): the history is the other frame slot's resolved image, which the render graph now reads as `FragmentPrevious`. It is fetched along the motion of the nearest surface in the 3 × 3 neighbourhood with a nine-fetch Catmull-Rom filter, clipped in YCoCg to the neighbourhood's variance box, and blended at 0.9 with inverse-luminance weights. The tone map reads the resolved image. The tone map and the resolve share one full-screen pipeline class (`VulkanFullscreenPipeline`).
- **SMAA (T18):** the reference implementation (Jimenez et al., MIT), downloaded at commit `71c806a` with every file matching GitHub's blob ID, vendored unmodified in `ThirdParty/smaa` with a manifest, `scripts/UpdateSmaa.cmake` and `cmake/RavenSmaa.cmake`; its license is staged for players. `Smaa.hlsli` selects the high preset and maps SMAA's porting macros onto the bindless textures (nearest samples become loads, since Raven's samplers filter linearly) and includes `SMAA.hlsl` by its path from the shader folder, so neither shader compiler needs another include directory. The tone map writes an 8-bit gamma-encoded image; then *SMAA edges* (luma), *SMAA weights* (with the area and search textures, uploaded once as engine textures by `VulkanSmaaTextures.cpp`) and the output pass's neighbourhood blend, which decodes again for an sRGB swapchain. No stencil: pixels without edges discard in the first pass and the second runs everywhere.
- **Setting:** `RendererConfig::Smoothing`, from `--anti-aliasing taa|smaa|none`; TAA is the default. The frame graph is built for the mode: TAA adds *Temporal*, SMAA adds *Tone map*, *SMAA edges* and *SMAA weights*, and `none` tone-maps the scene directly with no jitter and no history, so a still view gives identical frames once GI, which reuses the previous frame in every mode (GI-G step 6), is off too; the live check runs that way, since it compares unchanged screenshots exactly. The benchmark harness passes the same option. Choosing it in the player's settings waits for the quality settings (T15).
- **Device feature:** `independentBlend` is now required, since lines and blended sprites leave the motion target unwritten while filled surfaces write it; every desktop GPU and MoltenVK have it.
- **Not yet:** the sharpening slider the plan lists, and a history reset on camera cuts (the clipping limits a cut's ghost to a frame or two). *Both built in V10 step 5 ([record](#v10--sharpening-and-camera-cuts-2026-12-06)).*
- **Measurements** (laptop, 2560 × 1440, three runs each; V3 had no anti-aliasing):

  | Case | Mode | GPU typical (p50) | Anti-aliasing passes | FPS | V3 GPU |
  | --- | --- | --- | --- | --- | --- |
  | 50k field, every object moving | TAA | 4.91–5.06 ms | Temporal 0.32 ms | 139–141 | 4.40–4.52 ms |
  | 50k field, every object moving | SMAA | 5.00–5.12 ms | tone map 0.07, edges 0.08, weights 0.24, blend 0.10 ms | 140–141 | 4.40–4.52 ms |
  | 50k wall, every object moving | TAA | 3.85–3.86 ms | Temporal 0.29 ms | 162–165 | 3.49–3.50 ms |
  | Overlook | TAA | 2.22–2.23 ms | | 165 | 1.79 ms |
  | Overlook | SMAA | 2.19–2.20 ms | 0.06, 0.14, 0.07 ms (with tone map 0.06) | 165 | 1.79 ms |
  | Hall | TAA | 1.80 ms | | 165 | 1.41–1.46 ms |
  | Hall | SMAA | 1.68–1.70 ms | 0.06, 0.07, 0.06 ms (with tone map 0.06) | 164–165 | 1.41–1.46 ms |

  - **Cost:** about 0.3 ms per mode for its own passes, plus about 0.1–0.3 ms in the scene pass for the motion target and the previous positions. Every mode still writes the motion target; building SMAA's and `none`'s scene pipelines without it would save that share for them (open).
  - **CPU preparation:** unchanged (2.28–2.38 / 2.54–2.68 ms with every object moving).
- **Checked:** Debug runs of Overlook in all three modes log no validation or synchronization message; a zoomed crop shows the stair-stepped roof edges of `none` smoothed by both SMAA and TAA (`out/probe-aa-compare.png`). CPU tests 8/8, the GPU test 1/1 and the Debug live check pass.

### V4 — Sky and image-based lighting (2026-11-30)

- **Owner decisions (2026-11-30):** both kinds of sky, the computed one and photographs ("Both"), and the download of three Poly Haven skies (CC0, 2K Radiance HDR, 15.6 MB, each matching Poly Haven's MD5) into `Games/Samples/Content/Skies`.
- **Assets:** the `sky` kind (`.hdr`), decoded to half floats with the sky's mean luminance and its sun measured (docs/AssetSystem.md). `LightingComponent::Sky` names one; older scenes load unchanged and get the computed sky.
- **Computed sky:** single scattering by air molecules and haze (Rayleigh and Mie, with the usual Earth constants) in a 512 x 256 equirectangular image, rendered for the scene's sun. The scene gives the sun's illuminance at the ground, so the sun above the atmosphere is that divided by the air's transmittance; the sky's brightness and color follow from it, and the ground below the horizon reflects a quarter of the sunlight. The disc of the sun is drawn in the background, not in the maps.
- **Photographs:** scaled to `SkyLuminance` over their sun-capped mean, and turned about the vertical so their brightest point lies where the scene's sun comes from (delegated: no rotation setting to tune). Uploaded once with a mip chain.
- **Maps (T9, delegated in detail):** per frame slot, a reflection map (256 x 128, six levels for roughness 0 to 1, 64 GGX samples per texel with filtered importance sampling) and a diffuse map (32 x 16, 128 cosine samples); a 64 x 64 split-sum table for all. All are equirectangular 2D images, not cube maps, so they live in the bindless 2D array without a new binding; their poles are clamped half a texel in. The photograph's sun, every texel above 64 times its median luminance, is left out of the maps so the scene's sun is not counted twice. A slot rebuilds only when the photograph, its scale or turn, or the sun changes (`Environment` pass, before Shadows).
- **Shading:** `RavenShade`'s sky term reads the reflection map at the surface's roughness, the diffuse map at its normal and the split-sum table, which also replaces the analytic BRDF approximation; the even `SkyLuminance` light stays as the fallback while a photograph loads. Material shaders need no change.
- **Background:** `Sky.frag.hlsl`, a full-screen triangle in the scene pass at the far plane, tested equal to the cleared depth, after the opaque surfaces and before blended sprites; its motion is left to the camera for TAA.
- **Scenes:** Materials uses the midday photograph and Hall the night one (its moon aligned to the light); Overlook and Sponza use the computed sky. The dusk photograph is in the sample content for trying out.
- **Fixed in passing:** the upload's staging buffer is held by its frame slot until that slot's frame completes; the timeline's retire list covers only frames already submitted.
- **Checked:** CPU tests 8/8, the GPU test 1/1 and the Debug live check pass; Debug and Release runs of Overlook, Materials, Hall and Sponza log no validation message. Building the maps takes about 0.5 ms for the computed sky and 1.8 ms once for a photograph, then nothing while the sky is still. **Open:** a sun that moves every frame would rebuild the computed sky every frame, about 0.5 ms; a transmittance table or a smaller atmosphere image would make that cheaper.
- **Measurements** (laptop, 2560 x 1440, TAA, three runs each):

  | Case | GPU typical (p50) | Scene pass | FPS | Before V4 (V9) |
  | --- | --- | --- | --- | --- |
  | 50k field, every object moving | 5.35–5.50 ms | 3.24–3.41 ms | 133–134 | 4.91–5.06 ms, scene 2.89–2.99 ms |
  | Overlook | 2.55–2.56 ms | 1.76 ms | 165 | 2.22–2.23 ms, scene 1.29 ms |
  | Hall | 1.93–1.94 ms | 1.37 ms | 164–165 | 1.80 ms, scene 0.98 ms |

  - **Cost:** about 0.35–0.5 ms in the scene pass for the three map reads per pixel and the sky behind it; the Environment pass costs nothing while the sky is still.
  - **Unexplained:** the field's shadow pass measured 0.95–0.99 ms against 0.67–0.69 ms in V3 and V9, though V4 changed nothing it draws; still inside its 2.0 ms budget. To check against thermal variation in the next measurement.

### V5 — Exposure, tone mapping and color (2026-11-30)

- **Settings (V-D, T12):** on `CameraComponent`, appended so older scenes load unchanged: the exposure mode, compensation, limits and adaptation time; the tone mapper; contrast, saturation and white balance; and a grading table. The session resolves them into `SceneLook` each frame, leasing the table like any texture.
- **Tone curves:** AgX by default (Wrensch's fit of Sobotka's AgX), Khronos PBR Neutral, and ACES (Hill's fit). Before them, white balance (gains that make the chosen temperature white at unchanged luminance), contrast in log space around middle grey, and saturation; after them, sRGB encoding and the optional grading table on encoded colors. Every scene now has AgX's softer highlights in place of the clip at 1.
- **Automatic exposure:** an `Exposure` compute pass after the scene builds a histogram of luminance in cd/m² (128 bins over 2^-10 to 2^20, one pixel in 16); once the frame completes, the mean log luminance between the 10th and 90th percentiles gives the meter's EV100 (calibration constant 12.5), which the camera eases toward with time constant `AdaptationSeconds`. The two to three frames of delay are invisible in a one-second adaptation. The pass shares a new `VulkanReadbackCompute` with the depth range, which now wraps it too.
- **Samples:** Sponza adapts automatically; Overlook uses the sample warm evening grade (`Content/Grading/WarmEvening.png`, written by `scripts/MakeGradingTable.py`).
- **Checked:** CPU tests 8/8, the GPU test 1/1 and the Debug live check pass; Release runs of Materials, Overlook and Sponza log no validation message.
- **Measurements** (laptop, 2560 x 1440, TAA, three runs each): Overlook 2.59–2.60 ms of GPU time (V4 2.55–2.56), Hall 1.95 ms (V4 1.93–1.94), both at 165 FPS; the 50k field 5.51–5.69 ms at 134–136 FPS (V4 5.35–5.50). The tone map with AgX and the grading table costs 0.09 ms; the exposure pass is not recorded for a manual camera.
- **Open, carried from V4:** the field's shadow pass measured 1.03–1.08 ms, against 0.67–0.75 ms in V3 and V9 and 0.95–0.99 ms in V4, with nothing it draws changed; still inside its 2.0 ms budget. Its cause is to be found before the exit check (V10). *Resolved 2026-12-01 ([light cost](#v6--light-cost-trimmed-2026-12-01)): not a growth. Within one run the pass reads either about 0.7 or about 1.0 ms, in streaks, with nothing moving and without jitter; in the slow frames the passes after it read faster by about as much. The GPU overlaps the shadow pass with the independent passes around it, which V4 and V6 added, and the timestamps between passes share that time out differently from frame to frame. The frame's total is the cost to judge.*

### V6 — Local lights: decisions (2026-11-30)

- **Owner decision (2026-11-30):** the light types are **point, spot, rect and sphere** ("Point spot rect sphere is target"), after a comparison of the types engines offer (directional, sky, point, spot, sphere and tube sizes, rect, disc, spot patterns, emissive surfaces). Tube, disc and spot patterns are not in M8; emissive surfaces lighting others waits for global illumination (built with GI's G4, 2026-12-11).
- **Delegated:** rect lights get their exact diffuse light from the polygon's form factor and their highlights from the most representative point on the rectangle (Drobot, as in Frostbite), with no lookup tables; the linearly transformed cosines of Heitz 2016 would need their fitted tables downloaded, and are the upgrade if rect highlights need it. Sphere lights are point lights with a source radius, whose highlights also use a representative point (Karis 2013).
- **Delegated:** V6 lands in two parts. V6a: the four types, their component in real-world units (lumens, kelvin, metres), clustered culling and shading, without shadows. V6b: shadows for up to eight local lights in a shared atlas, which needs the culling of many views in one pass, since a point light alone has six.

### V6a — Local lights without shadows (2026-11-30)

- **Component:** `LocalLightComponent` (point, sphere, spot, rect) in lumens, kelvin and metres; spots and rects face the entity's +Y, a rect's width runs along +X. The session gathers them each frame with their world transforms; values no light can have are left out.
- **Clusters:** the lights reaching the camera's frustum, up to 1,024 and the nearest first, go to the slot's mapped light buffer; the `Lights` compute pass lists, for each of 16 x 9 tiles by 24 geometric depth slices, up to 64 lights whose range reaches the cell. The light, range and index buffers are the frame set's bindings 1 to 3, which every stage may read.
- **Shading:** inverse-square falloff windowed to the range (Karis 2013); spot cones with a smooth edge; sphere highlights from the representative point, with the lobe widened to keep its energy; rect diffuse light from the polygon's form factor and highlights from the panel's most representative point (Drobot 2014). Intensity is lumens over 4 pi for point, sphere and spot (a spot's cone does not change its brightness), luminance is lumens over pi times the area for a rect.
- **Samples:** Hall's torches are sphere lights, its braziers point lights, a lantern over the well a spot light and a lit window in the west wall a rect light; Hall's camera now adapts its exposure. `Benchmark-Windows3D.py scale --lights N` adds N point lights over the near part of the stress grid.
- **Fixed in passing:** lit vertex programs compiled for live reload in Debug keep Material.hlsli's light buffers, so the vertex interface now includes them.
- **Checked:** CPU tests 8/8, the GPU test 1/1 and the Debug live check pass; Release runs of Hall log no validation message.
- **Measurements** (laptop, 2560 x 1440, TAA, three runs each):

  | Case | GPU typical (p50) | Scene pass | Lights pass | FPS |
  | --- | --- | --- | --- | --- |
  | 50k field, every object moving, 256 lights | 7.93–8.02 ms | 5.57–5.68 ms | 0.21 ms | 108–110 |
  | 50k field, every object moving, no lights | 5.58–5.81 ms | 3.44–3.46 ms | 0 | 130–133 |
  | Hall, 16 lights | 4.02–4.33 ms | 3.41–3.74 ms | 0.02 ms | 151–165 |
  | Overlook, no lights | 2.70–2.75 ms | 1.83 ms | 0 | 165 |

  - **Budget:** 256 lights in view stay far above the 60 FPS floor (about 8 ms of 16.6), but cost 2.1 ms in the scene pass; Hall's 16 overlapping lights cost about 2.1 ms too, since every pixel of the hall is within reach of most of them. To be trimmed before the exit check: tighter light records, the rect path kept out of the common loop, and finer clusters near the camera.

### V6b — Local light shadows (2026-11-30)

The owner chose to build the shadows before trimming the light cost ("the shadows implementation first. And let's see how the project goes").

- **Switch:** `LocalLightComponent::CastShadows`. Of the lights listed for the view, the eight nearest the camera that cast shadows draw them each frame; the rest light unshadowed.
- **Atlas:** one 4096 x 3072 depth image per frame slot (48 MB), 8 x 6 tiles of 512 x 512, so eight point lights fill it. A point or sphere light takes six cube-face tiles, a spot one tile covering its cone, and a rect one tile covering a 120-degree cone along its forward axis (beyond that its light is unshadowed). Each view reaches four texels past what it must cover, so the shading filter never reads a neighbouring tile. A sphere's view starts at its surface, so its own ball casts nothing. The tiles' world-to-clip matrices are the frame set's binding 4.
- **Culling:** each shadowed light is one more GPU-scene view (5 to 12), culled with the box around its reach (point, sphere) or its view's sides and far end (spot, rect), in the same pass as the camera and the cascades. All six faces of a point light draw from that one list; the pushed view index picks the tile's matrix in the vertex program.
- **Drawing:** the new `Local shadows` pass draws each tile with the cascades' caster pipelines (cut-out and material vertex offsets included, the same depth bias and depth clamp), into the atlas cleared to the far plane. *G8 (2026-12-20): with depth clamp, casters reaching behind a point light let it through a wall beside it; local tiles now clip at their near plane with a clip distance (docs/GlobalIlluminationDesign.md, G8).*
- **Shading:** `RavenLocalShadow` picks a point light's face by the major axis from the light, moves the position along the geometric normal by one to three shadow texels at its distance (more at grazing light), and runs the cascades' 3 x 3 filter, now shared as `RavenShadowFilter`.
- **Samples:** every Hall light casts shadows (sixteen, eight drawn). `Benchmark-Windows3D.py scale --shadowed N` (and `SamplesTool create-benchmark ... [lights] [shadowed]`) lets the first N stress lights cast.
- **Seen:** in Hall the pillars now keep torchlight off the walls behind them and the ceiling beams shade the walls' tops. At first each torch's flame ball, beside its own light, also cast a dark disc onto its pillar.
- **Per-mesh shadows (owner decision, 2026-11-30):** after a comparison of how Unreal (a mesh's Cast Shadow, lighting channels), Unity (Cast Shadows Off/On/Two-sided/Shadows Only, shadow layers, a light's shadow near plane) and Godot (cast shadow modes, a light's shadow caster mask) handle it, the owner approved the recommendation: `StaticMeshComponent::Shadows` On, Off or Only now, for the sun and local lights alike; light layers that exclude meshes from one light's shadows wait until carried lights (an RPG hero's torch) need them. Two bits of the object record carry it, and GPU culling leaves Off meshes out of shadow views and Only meshes out of the camera's, at no per-frame cost. Hall's flames, braziers' fires and window pane are Off, and its torch flames now sit at their lights, which removed the discs.
- **Checked:** CPU tests 8/8, the GPU test 1/1 and the Debug live check pass, before and after the per-mesh setting; Debug Hall runs log no validation message.
- **Measurements** (laptop, 2560 x 1440, TAA, three runs each; pass times are typical frames):

  | Case | GPU typical (p50) | Scene pass | Local shadows pass | Prepare (culling) | FPS |
  | --- | --- | --- | --- | --- | --- |
  | 50k field, every object moving, 256 lights, all may cast (8 drawn, 48 tiles) | 8.36–8.55 ms | 5.80–5.89 ms | 0.12 ms | 0.81–0.82 ms | 100–102 |
  | Same, no light casts | 8.28–8.32 ms | 5.90–5.91 ms | 0.02 ms (clear) | 0.69–0.70 ms | 103.5–106 |
  | Hall, 16 lights, 8 shadowed | 4.52–4.56 ms | 3.78–3.81 ms | 0.13 ms | 0.02 ms | 164–165 |
  | Overlook, no lights | 2.75–2.77 ms | 1.86–1.87 ms | 0.02 ms | 0.02–0.03 ms | 165 |

  - **Cost of the shadows themselves:** about 0.25 ms on the field (0.12 ms drawing, 0.12 ms more culling) and 0.4 ms in Hall (0.13 ms drawing, about 0.3 ms sampling).
  - **Cost to scenes without shadowed lights:** the scene pass with 256 unshadowed lights grew from 5.57–5.68 ms (V6a) to 5.90 ms, about 0.25 ms, from the larger light loop; it belongs with the light-cost trim. Scenes without local lights (Overlook) are unchanged.
  - CPU preparation is unchanged (2.7–2.8 ms p95 on the field).

### V6 — Light cost trimmed (2026-12-01)

The owner asked to trim the light cost after the V6 commit. Measured first with a probe over a Release snapshot, switching parts of the shading off: on the 50k field the 256 lights cost 2.6 ms of the scene pass; in Hall the 16 lights cost 3.0 ms, of which shadow sampling was 1.0 ms.

- **Depth slices fitted to the lights:** the clusters' 24 depth slices ran from the camera's near plane (0.1 m) to its far one (600 m on the field), about 26 m deep each at 60 m, so each held lights no pixel in it reaches. They now span only the depths the listed lights reach; nearer and farther pixels, which no light reaches, fall in the first and last slices. Field scene pass 5.8 -> 4.6 ms; Hall unchanged, since its lights really do overlap every pixel.
- **Depth prepass:** a `Depth` pass now writes the camera's depth for every opaque mesh with the lit vertex program itself (its position marked `precise`), and the scene pass shades only surfaces whose depth equals it (`Mode::Prepassed`), so each pixel is lit once instead of once per surface drawn over it. Cut-out meshes skip the prepass and draw as before, so no alpha test has to match. Material shaders with a vertex offset write their prepass with their own vertex program. It is also the depth V7's ambient occlusion needs before lighting. Hall's scene pass went from 4.5 to 2.3 ms; on the field, which is limited by vertex work (50k spheres and cubes) and has little overdraw, the pass costs 2.4 ms and the scene pass shrinks by about as much.
- **Kept as is:** the rect light's code in the common loop (taking it out saved 0.1 ms in Hall, nothing on the field) and the 3 x 3 shadow filter (0.65 ms for Hall's eight shadowed lights after the prepass; a cheaper filter belongs to the quality settings, V10).
- **Checked:** CPU tests 8/8, the GPU test 1/1, and the Debug live check twice; Debug Hall shows no seams or speckles from the prepass. A first live run timed out once after Hall loaded while the cut-out prepass pipeline still left a vertex output unread (a validation warning); with cut-outs out of the prepass both runs passed with no validation message.
- **Measurements** (laptop, 2560 x 1440, TAA, three runs each):

  | Case | GPU typical (p50), before -> after | Scene pass | Depth pass | FPS, before -> after |
  | --- | --- | --- | --- | --- |
  | 50k field, every object moving, 256 lights, 8 shadowed | 8.36–8.55 -> 8.48–8.67 ms | 5.80–5.89 -> 3.19–3.35 ms | 2.34–2.44 ms | 100–102 -> 107–110 |
  | Same, no light casts | 8.28–8.32 -> 8.30–8.73 ms | 5.90–5.91 -> 3.21–3.38 ms | 2.41–2.47 ms | 103.5–106 -> 106–111 |
  | Hall, 16 lights, 8 shadowed | 4.52–4.56 -> 2.69–3.14 ms | 3.78–3.81 -> 1.86–2.32 ms | 0.03–0.05 ms | 164–165 (display limit) |
  | Overlook, no lights | 2.75–2.77 -> 2.35–2.41 ms | 1.86–1.87 -> 1.12–1.23 ms | 0.28–0.32 ms | 165 (display limit) |

  - The lights' share of the field's scene pass is now about 0.65 ms (2.6 before). The field's GPU total is unchanged, since the prepass's vertex work equals what the scene pass saved; vertex cost there waits for mesh detail levels, after M8.
  - CPU preparation on the field read 3.0–3.7 ms p95 (2.7–2.8 before), whose top is above the 3.5 ms CPU budget (section 9; this line first said a 5 ms budget, corrected under CQ2-RFRAME-04 step 1); the trim adds only a per-light depth to the upload and one recorded pass, so this is to be watched in the exit check (V10).

### Code-quality fixes before V7 (2026-12-02)

The owner chose option (b) of [CodeQualityAssessment-2026-12-01.md](CodeQualityAssessment-2026-12-01.md): its defects, the synchronization gap and the shared homes V7 builds on land before V7, and every other finding rides with a step in `TODO.md`'s tracking table. What changed in the renderer:

- **Render-graph read merge (CQ2-RFRAME-01; delegated: the subset rule).** A read after reads in the same layout merged with no barrier even when it came from a new stage, so the fragment reads of scene color and depth after Exposure's and Depth range's compute reads had no dependency on the attachment writes. Now a read merges only when the earlier barrier already covers its stages and access; otherwise a same-layout barrier from the earlier readers' stages chains to it, and the state keeps both. One more barrier per frame with SMAA or none, two with TAA.
- **Texture transitions (CQ2-RRES-01)** name every stage that can sample a bindless texture (vertex, fragment, compute), not only fragment.
- **Shadow filter centred (CQ2-RLOOK-09).** The 3 x 3 filter's four gathers read texels from the position to three after it, so every shadow edge sat one texel off; they now read 1.5 texels each way. Its reach, the normal offsets and the margins are named in `Raven/Limits.hlsli` with the inequalities they keep (`static_assert`ed in C++): the cascade caster margin grew from 4 to 5 texels to cover the largest normal offset plus the reach.
- **Shared limits (CQ2-RLOOK-04, -05).** `Raven/Limits.hlsli` holds the cluster grid, shadow tile, exposure histogram, light shapes, tone curves and record flag bits for both languages; the lighting records keep the typed enums.
- **Debug lines (CQ2-RLOOK-01)** are pulled toward the camera again: the nudge still assumed forward depth, so since V1 it pushed collider and debug lines behind the faces they lie on.
- **Pass timing (CQ2-RFRAME-02):** the frame trace has 32 pass columns, and the frame renderer rejects a graph with more, instead of dropping the last pass's time.
- **Shared helpers (CQ2-RRES-02, -13, CQ2-RFRAME-08, CQ2-RRES-04):** `VulkanCommands` (barriers, compute pipelines, creation checks, enumeration), one `FramesInFlight`, and a shader program table that names each row's program and reload group, rejects a shifted row when it compiles, and checks each loaded program's stage at start-up. A full-screen shader edit re-bakes the environment maps only when it touches their programs.
- **Validation in the live check (CQ2-BLD-13):** the check now also runs Hall in TAA and SMAA under validation, sets the layer's current synchronization setting (`VK_KHRONOS_VALIDATION_VALIDATE_SYNC`), and counts every line the debug messenger logs, since current layers leave the message ID out of the text. Open: a probe build with barriers deliberately removed reported no hazard, so the layer is not yet shown to catch one (rule 13).
- **Checked:** Debug build, all nine tests, the determinism check (tick-2 and final hashes identical before and after skipping the second Jolt build at scene start), the live check with the validated TAA and SMAA runs, and a Hall capture with no validation message. Not measured: the build-time saving of turning module scanning off (the finding estimates 0.6-0.7 s per host edit build).

### V7 — Ambient occlusion and height fog (2026-12-02)

The owner chose to finish M8 before the editor (2026-12-02); V7 followed the planned order.

- **Ambient occlusion (T10; delegated: the method and its settings).** Ground-truth ambient occlusion (Jimenez 2016, in the form of Intel's XeGTAO) as two compute passes at half resolution, after the depth prepass: `Ambient occlusion` traces 4 slices of 4 steps each way per texel from the prepass depth (2 slices until 2026-12-30), with normals reconstructed from depth, and `Ambient occlusion blur` averages 5 x 5 texels, each weighed by how far its depth lies from the plane through the centre (by its depth alone until 2026-12-30; see the noise tile below). The scene pass upsamples by depth and applies it to ambient (sky) light only, never to the sun or local lights, which have shadows: the darker of the material's occlusion map and the screen's, plus specular occlusion for reflections (Lagarde and de Rousiers 2014). Reach 1 m (`AmbientRadius`); the noise turns every frame only under TAA, which averages it, and stays still otherwise, so it does not flicker. Cut-out materials do not occlude, since they skip the prepass.
  - **The noise tile (2026-12-30, delegated).** The owner saw "wave or noise" in the shadows of Knights close to the camera. It was this pass: interleaved gradient noise with 2 slices left diagonal stripes that the 5 x 5 blur did not remove, and temporal anti-aliasing cannot average them on units that move. The stripes slid every frame, and they showed mostly in shadow, where ambient light is all there is. The sun's shadow edges were clean with TAA, with SMAA and with GI off ([CrowdsDesign.md](CrowdsDesign.md#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25) has the cascade half of the report). Three changes:
    - The slice and step offsets come from a tile `RAVEN_AMBIENT_TILE` (5) texels wide, ((x + 2y) mod 5, (2x + y) mod 5), and the blur's window is as wide, so every window holds each pair once and a smooth surface's pattern cancels. Simulated, it leaves about 1/70 of interleaved gradient noise's pattern in a whole window and less in partial ones; a 25-value blue-noise tile and a Hilbert-curve sequence did worse in partial windows. The tile's size must stay odd and not a multiple of 3 (the shader stops the build otherwise).
    - The blur weighs each texel by its distance from the plane through the centre, in inverse depth, so a slope seen at a grazing angle keeps its whole window and the cancellation holds there. A centre one texel wide between two edges (a spear, a far unit's leg) has no plane and is weighed by depth alone, as before.
    - 4 slices in place of 2. The tile alone removed the stripes but not the noise's strength: in the still close view under TAA, frame-to-frame AO change read 0.88 of 255 with 2 slices, 0.55 with 4, 0.92 with 8 steps, 0.62 with 3 slices of 6 steps, 0.50 with 4 of 8, and 0.64 with a 9 x 9 blur (`out/shadow-probe/aovar`). The trace cost 0.14, 0.24, 0.23, 0.26, 0.41 ms and the 9 x 9 blur 0.39 against 0.13, so 4 slices buy the most for the least.
    - **Cost** (Battle, 2560 x 1440, high, typical / slow 5%; `out/benchmark-battle-uegpa_zg` against `out/benchmark-battle-qmevmams`): the trace 0.23 / 0.23 ms from above and 0.34 / 0.36 close, from 0.13 / 0.14 and 0.20 / 0.21; the blur 0.12–0.13 as before. Both views still pass the frame budget, with the same two CPU rows over.
    - **Seen:** close to moving Knights, the diagonal hatching is gone with TAA and SMAA alike; a faint fine texture remains on the nearest helmets (`out/shadow-probe/moving-before-after.png`).
- **Height fog (delegated: the model, the component's units, where it applies).** A `FogComponent` in real-world units (visibility in metres at its base height, base height, halving height, albedo, sun scattering), converted to an extinction and a falloff per metre. Its density falls off exponentially with height, so the fog along each ray has a closed form (as in Unreal's and Frostbite's height fog) and needs no ray marching; the sun lights it with a Henyey-Greenstein phase and the sky evenly. It is applied where surfaces and the sky are shaded (`Fog.hlsli`, used by `RavenShade` and `Sky.frag`), so a blended surface gets its own distance's fog. Sprites are left unfogged, since world sprites often mark what the player must see; the sun lights the fog without shadows. A fog value outside its range leaves the fog out with one log line and keeps the rest of the lighting (rule 12).
- **Render graph:** images a compute pass writes whole (storage images in the general layout, `ComputeWrites`) and images at a fraction of the output size (`Divisor`); shader interfaces check `rgba16f` storage images. The sky's full-screen pipeline may read the frame set, for its fog.
- **Debug view (T14):** F7 adds *ambient occlusion*. Views that do not show the scene's light (unlit, normals, ambient occlusion) no longer feed automatic exposure, so switching back needs no readaptation; before, the unlit and normals views moved the exposure too.
- **Samples:** Overlook has an evening haze (2.5 km visibility, halving every 25 m, sun scattering 0.7). Hall keeps no fog: indoors the unshadowed sun would light it.
- **Code quality riding with V7 (TODO tracking table):** the live check's material-header fixture is a comment marker; `Material.hlsli` keeps the contract and includes the internal `Shadows.hlsli` and `LocalLights.hlsli`; `GameSession::Render` and `VulkanFrameRenderer::BuildGraph` are split into named steps; readback results are taken once. The rest of V7's row moved to V8, V10 or the next build-system change, each with its reason.
- **Checked:** Debug build, all nine tests, the live check with the validated TAA and SMAA runs and the new view; Hall and Overlook captures with no validation message. Hall's settled brightness fell about 4% (corners and contact areas), with exposure compensating.
- **Measurements** (laptop, Release, 2560 x 1440, TAA, three runs each; before is the light-cost record):

  | Case | GPU typical (p50), before -> after | Ambient occlusion (trace + blur) | Scene pass, before -> after | FPS |
  | --- | --- | --- | --- | --- |
  | Overlook (haze) | 2.35–2.41 -> 2.84–2.87 ms | 0.28 ms | 1.12–1.23 -> 1.41 ms | 165 (display limit) |
  | Hall, 16 lights, 8 shadowed | 2.69–3.14 -> 3.69–3.84 ms | 0.40–0.41 ms | 1.86–2.32 -> 2.51–2.62 ms | 165 (display limit) |
  | 50k field, 256 lights, 8 shadowed | 8.48–8.67 -> 9.31–9.84 ms | 0.30–0.31 ms | 3.19–3.35 -> 3.47–3.57 ms | 99–101 |
  | Same, no light casts | 8.30–8.73 -> 9.15–9.42 ms | 0.30–0.31 ms | 3.21–3.38 -> 3.49–3.54 ms | 101–102 |

  - Ambient occlusion costs 0.28–0.41 ms; with TAA (0.32 ms) and the output pass (0.09 ms) about 0.8 ms of the 2.0 ms budget for AO, bloom, tone mapping and anti-aliasing is used, leaving about 1.2 ms for bloom (V8). The scene pass grew 0.2–0.3 ms from sampling the occlusion and the fog.
  - On the field the depth pass read 2.6–2.9 ms against 2.34–2.47 before; it does nothing new, so this is likely the shared-time effect between neighbouring passes recorded under the code-quality fixes, now that compute passes follow it. The whole frame grew 0.8–1.2 ms there and stays far inside the 60 FPS floor (16.6 ms).
  - CPU preparation on the field read 2.97–3.21 ms p95 in one run set and 3.87–4.41 ms in the other, against 3.0–3.7 before; V7 adds no per-frame CPU work beyond one more component view, so this is run-to-run spread, already flagged for the CPU budget work in V10 (CQ2-RFRAME-04).

### V8 — Code quality riding with V8 (2026-12-05)

V8's row of the TODO tracking table (rule 7) landed before the V8 features, so bloom, decals and outlines build on the shared pipeline code. Captures of eight scenes (Perspective, Gallery, Assemblies, Puzzle, Collection, Overlook, Hall, Materials; Debug) match the commit before it: every scene identical except Materials, with 11 pixels 1/255 apart.

- **One graphics-pipeline path (CQ2-RRES-03 steps 1-4, CQ2-RLOOK-12 steps 1-3).** `VulkanGraphicsPipeline` holds a named `GraphicsPipelineDesc`, `CreateGraphicsPipeline`, `CreatePipelineLayout` and an owner for the pair; the full-screen, overlay, debug-line and lit pipelines are built through it. The color pipeline takes a `Desc` instead of 13 positional arguments, and its per-mode states (color, motion, blending, polygon mode, depth bias, depth write and test) are one table checked in order at compile time. The tone map is a plain full-screen pipeline with a typed `Record`; `VulkanToneMapPipeline.hpp` and the unused `ClampsDepth` are gone. Step 4 was the row's step 3 plus one: outlines add a mode, so the table came first. Step 5 (one layout and vertex module per build) is not in the row and stays with CQ2-RLOOK-15 steps 2-3.
- **The frame renderer holds its pipelines whole (CQ2-RFRAME-05)**, with `IsComplete()`; the formats stay as separate members, so no second copy remains. One `CasterFor` and one material-pipeline lookup serve the shadow, local-shadow, depth and scene passes (CQ2-RFRAME-07). The frame uniform's dead cluster mapping is gone.
- **Shader interfaces in their own file (CQ2-RFRAME-06 item 4):** `EngineShaderInterfaces.cpp/.hpp` (renamed from `LitShaderInterfaces`) with `CheckEngineProgram`; `VulkanContext.cpp` fell from 1,313 to 1,112 lines.
- **Shared shader math (CQ2-RLOOK-02, -10 steps 1 and 3, -16).** `Raven/Brdf.hlsli`, `Raven/Equirect.hlsli` and `Raven/Common.hlsli` hold the BRDF, equirectangular sampling, luminance, sRGB and camera-motion helpers once; the environment passes, the BRDF table, tone map, SMAA, sky, sprites, debug lines, TAA, exposure and the wireframe view use them (the wireframe view's grey moved from Rec.601 to Rec.709 weights). The struct names that `Material.hlsli` exports to game shaders carry the `Raven` prefix (`RavenFrameRecord`, `RavenObjectData`, `RavenMaterialData`, `RavenMeshData`, `RavenDrawCommand`). `RavenMaterialAlpha` serves the surface and the shadow pass.
- **Material shaders (CQ2-RLOOK-14, -15 step 1, -17 step 1).** Stripes and Wave use `RavenGetSurface` and `RavenShade`; `RavenApplyLighting` is marked compatibility-only. A material file with both a shader line and `alpha-cutoff` is rejected. The offset hook says that its own motion is not tracked, so fast offsets soften under TAA.
- **Depth prepass invariance (CQ2-RLOOK-03 step 1):** `Color.vert`'s clip position is `Invariant` (confirmed with spirv-dis), so the prepass and the scene pass agree on depth on any driver.
- **Leftovers (CQ2-RFRAME-09, -12 steps 1-2, CQ2-RRES-07 steps 1-3, -08, -11, CQ2-RLOOK-06).** Dead helpers, members and parameters are gone (`TransformBounds`, `Intersects`, `MaxCullPlanes` and its throw, `DescriptorIndexing`, `DrawIndirectCount`, the shader-module path constructor, `GetFormat`, `GetLevels`, `VulkanBuffer`'s physical-device parameter); plane counts are checked at compile time; the validation callback is `noexcept`; the environment compares its whole stored inputs instead of an index-read key; stale comments are fixed. The render graph keeps its attachment and tick scratch between frames. **CPU preparation now includes material-pipeline publishing and the upload submit** (RFRAME-12 step 1), so it reads slightly higher than earlier records for the same work.
- **Material shaders follow engine includes (CQ2-RRES-06 steps 1-5).** A watched asset's decode can name the other files it read; `SettledFileWatch` watches them and, after a reload, starts the new watch from what the import read, so an edit saved just after a reload is still seen (a race the live check found in the first version). Editing `Raven/Material.hlsli` now recompiles Stripes and Wave as well as the engine programs. Material compiles take the import's stop request, and an offset's vertex program compiles beside the fragment program, on its own thread because both wait on a compiler process (docs/JobSystemDesign.md keeps such waits off the shared workers; the finding said "a job"). The watcher's DXC dependency scan (about 55 ms) now starts beside the compile instead of before it (`cmake/CompileShader.cmake`): a material compile went from about 225 to 205 ms. Wave (with an offset) and Stripes (without) both import in 125–135 ms in Debug, about 235 ms from save to publication with the 100 ms settle, against the 340 ms the finding estimated for an offset material. The live check gained a step: a `Material.hlsli` edit must reload Stripes.
- **Moved, with reasons (TODO tracking table):**
  - CQ2-RLOOK-03 step 2 (profile the depth pass in Nsight) and steps 3-4 that depend on it: Nsight is not installed, and installing it is a download that waits for the owner's yes. Moved to V10, which measures the exit check.
  - CQ2-RRES-13 step 1 (one list of required device features): it is due before a step adds a device feature, and V8 plans none (bloom is compute, decals and outlines use what the renderer has). Moved to "before the next device feature"; if a V8 feature turns out to need one, it lands first.
  - CQ2-RLOOK-10 step 1's column transform: its only users are `Color.vert` and `Shadow.vert`, which its step 2 (`Raven/View.hlsli`) edits; it moves with that step.
  - CQ2-RRES-08's mesh comment: the finding puts it with CQ2-RRES-09.
- **Found (pre-existing):** a material with a shader line keeps only the shader's named textures in its four texture slots, so the material file's own maps (base color, normal, ORM, emissive) are dropped, and `RavenGetSurface` reads the named textures as if they were those maps. Stripes was reading its pattern as a base-color map and multiplying it in twice once ported; it now sets its base color itself, and `RavenGetSurface`'s comment says so. Letting a shader material use both needs more texture slots per material record; it is in the tracking table as an open item.

### V8 — Bloom (2026-12-05)

Built as T11 says, with the details delegated and recorded here.

- **The chain.** Jimenez's bloom for Call of Duty: Advanced Warfare (SIGGRAPH 2014), in two compute shaders (`BloomDown.comp.hlsl`, `BloomUp.comp.hlsl`). Six levels from 1/2 to 1/64 of the output (`RAVEN_BLOOM_LEVELS`, `rgba16f` images the render graph owns). Each downsample reads 13 taps as five overlapping boxes; the first one weighs its boxes by brightness (Karis average), so one very bright pixel cannot make a flickering spot, and a tap that is not a finite number counts as black. Each upsample is a 3 × 3 tent added into the level above it. One graph pass, "Bloom", records all eleven dispatches with a memory barrier between them; the graph images it writes are now also sampled, through a second bindless element in the general layout (`GetGeneralBindlessElement`).
- **Mixing.** The output pass mixes the largest level into the image by `lerp(color, glow / levels, strength)` before white balance and tone mapping. Mixing, rather than adding, keeps the image's total light: bloom spreads light and never adds any. The input is the TAA resolve when TAA is on and the scene color otherwise; the debug views that do not measure exposure skip it.
- **Control.** `CameraComponent::BloomStrength` (0 to 1, default 0.04; 0 turns the pass off) reaches `SceneLook`. There is no threshold: physically based bloom spreads every pixel a little, and only bright ones show it (as Unreal's and Frostbite's do).
- **Reload.** Both programs are `ShaderReloadGroup::Bloom`: they publish together, and frames in flight keep the old pipelines.
- **Cost (Release, minimum-spec laptop, 2560 × 1440, three runs each).** The Bloom pass reads 0.23–0.25 ms typical (p50) and 0.24–0.28 ms on slow frames (p95) in Overlook and Hall, and 0.26–0.27 / 0.29 ms on the 50k field with 256 lights, all allowed to cast. With the output pass (0.11–0.13 ms), TAA (0.29–0.34 ms) and ambient occlusion (trace and blur, 0.30–0.47 ms), the "AO, bloom, tone mapping and AA" line is about 1.1 ms on slow frames against its 2.0 ms budget. Whole-frame GPU typical: Overlook 3.06–3.09 ms (V7: 2.84–2.87), Hall 3.97–4.08 ms (3.69–3.84), the field 8.93–9.31 ms (9.31–9.84, run-to-run spread); the field runs at 101–104 FPS.
- **Checks.** Debug validation is clean in eight captured scenes (`out/captures/v8-bloom`); they differ from the V8 code-quality reference as bloom should, most in Hall, where the lamps gain a soft glow. The reference images are rebaselined in V10 with the rest of the look, for the owner's review.

### V8 — Outlines, decals and the screen mask (2026-12-05)

Built as T17 and step 9 say, with the details delegated and recorded here.

**Outlines** (`OutlineComponent`: color, width in pixels, Visible or Always).

- **Object image.** Outlined meshes draw a second time, into an `rgba8` "Outline" image with its own depth, from the camera's view without jitter (pushed view `RAVEN_OUTLINE_VIEW`), so the line does not shimmer under TAA. The GPU culls them into their own view (`RAVEN_CULL_OUTLINE`, view 13): the object record's outline word (`GpuObjectData::Outline`: sRGB color, width, Always and present bits) selects them, so nothing is drawn and the two passes record nothing when no object is outlined. Each pixel stores the color and width of the nearest outlined surface.
- **Visible versus Always.** A Visible outline's fragment is dropped where the scene's depth is nearer by more than 2 cm plus 1% of the distance. The test takes the farthest scene depth of a 3 × 3 neighbourhood, because the scene depth is jittered and the outline image is not: without it, one-pixel specks appeared inside overlapping units. Always skips the test.
- **Edge pass.** A compute pass ("Outline edges" since V10; "Outline rows" before) finds, for each pixel, the nearest covered pixel within 8 pixels by exact Euclidean distance: along its row first, then along its column over those row results. Coverage is `saturate(width + 1 - distance)`, so edges are smooth at any width. Covered pixels get no line, so outlined objects that touch on the screen share one outline (a selected group reads as one shape).
- **Where it is drawn.** In display-linear color after tone mapping and grading, before the output is encoded: after the TAA resolve, before SMAA's blend, or straight on the image with no anti-aliasing. The line keeps its authored color under any exposure.
- **Material shaders.** A material with a vertex offset gets its own outline pipeline, so the outline follows the moved surface. Sprites are not outlined (a known limit; selection of sprites is a game decision).

**Decals** (`DecalComponent`: picture, linear tint and opacity, emitted luminance, sort order).

- **In the clustered lists.** Decals touching the view, the nearest 1,024 (`MaxDecals`), go to a mapped buffer at the frame set's binding 5 (`RavenDecalData`: world-to-box rows, tint, bounding sphere, picture element and luminance), sorted by sort order. The `Lights` compute pass lists each cluster's decals after its lights, up to 32 per cluster (`RAVEN_CLUSTER_MAX_DECALS`), from the same index buffer; cluster ranges grew from two words to four (first light, light count, first decal, decal count). The pass runs when the frame has lights or decals, and the depth slices are fitted to the depths both reach.
- **Projection and blending.** Each lit surface reads its cluster's decals before it is lit (`RavenApplyDecals`, internal `Decals.hlsli`, called at the start of `RavenShade`'s lit path), so decals take the scene's light, shadows and fog. The picture projects down the box's -Z axis; it fades where the geometric normal turns from the box's Z axis (full at a cosine of 0.5, none at 0.2) and over the outer fifth of the box's half-height. It replaces the base color by its coverage and turns metal to paint (`Metallic` toward 0), and adds `EmissiveLuminance` in cd/m². Pictures are sampled with gradients from the world position's derivatives taken before the loop, so mip selection is right inside it.
- **Gathering.** `GameSession::GatherDecals` reads `DecalComponent` with the world transform; a value outside its range or a box that cannot be inverted is left out with one log line, and a decal whose picture is still loading waits for it.
- **Known limits.** No per-mesh opt-out yet, so a decal box also covers what stands in it (units at a selection circle's edge); thin boxes and the facing fade keep this small. No normal or roughness decals. Unlit surfaces, sprites and the sky take none. Past 32 in one cluster, the topmost in sort order are left out there.

**Screen mask** (`GameServices::SetScreenMask`, `ScreenMask`).

- **A mask over the ground, not the screen.** The game gives a grid of byte values over a rectangle of the world's XY plane (up to 2,048 on a side), and every surface looks its place up by world X and Y as it is shaded. A grid in screen space would make the game re-project its visibility at every camera move; a ground grid is what RTS fog of war already keeps. The grid is filtered between values, and places outside the rectangle clamp to its edge.
- **What it does.** `RavenMaskSurface`, after fog in both of `RavenShade`'s paths, blends toward the color grayed to `HiddenSaturation` and dimmed to `HiddenBrightness` as the value falls from 255 to 0. The sky, sprites and the UI are not masked.
- **Upload.** The engine copies the values into an engine-owned `rgba8` texture (linear) and sends it with the frame's texture uploads, beside the text's new glyphs, only when the game set new values; a new grid size makes a new texture. The mask clears when the scene changes. Frame uniform: `Mask` and `MaskArea` (now 816 bytes).
- **Sample.** The Samples game's `FogOfWar` system (`FogOfWarComponent`, `VisionComponent`) draws Overlook's fog once per scene start: the near base and the selected units see their ground, the far scouts a patch, and the rest is explored ground.

**Samples.** Overlook: green selection circles under the 30 selected units, a glowing rally ring across the crossroad over the road and grass, and the fog of war. Hall: a faintly glowing ward circle across the far rug's end and the floor. The circle picture comes from `scripts/MakeDecalTexture.py` (`Content/Textures/Decals/SelectionRing.png`).

- **Cost (Release, minimum-spec laptop, 2560 × 1440, three runs each).** Overlook, with 34 outlined units, 31 decals and the fog of war: the two outline passes read 0.27–0.28 ms typical (p50; "Outlines" 0.02, "Outline rows" 0.25–0.26) and the output pass grew from 0.13 to 0.35–0.37 ms (0.39–0.44 ms on slow frames, p95) for the column search, so outlines cost about 0.5 ms; the scene pass grew from 1.40 to 1.46–1.65 ms for the decals and the mask; the Lights pass now runs for the decals (0.03 ms). Hall, with one decal and no outlines: the scene pass grew from 2.59 to 2.69–2.71 ms; the outline passes record nothing (0.01 ms of timestamps). Whole-frame GPU typical: Overlook 3.87–4.07 ms (bloom: 3.06–3.09), Hall 4.12–4.24 ms (3.97–4.08); the 50k field, which has none of these, 9.18–9.32 ms at 101.6–102.0 FPS (8.93–9.31), with CPU preparation 2.95–3.77 ms p95. Every budget in section 9 holds: AO, bloom, tone mapping and AA read about 1.2 ms typical with the outline composite inside the output pass. *To be trimmed before the exit check (V10):* the outline row pass and the column search read 17 texels a pixel over the whole screen; loading each group's rows once into shared memory, or limiting both to the outlined objects' screen rectangle, should bring outlines near 0.1 ms. *Done in V10 step 2: about 0.17 ms ([record](#v10--outline-trim-2026-12-05)).*
- **Checks.**
  - Debug and Release build without warnings; the nine CTest tests pass, the determinism check included.
  - Eight captured scenes in Release (`out/captures/v8-outline`, `v8-decal-all`, `v8-mask-all`): each step leaves the scenes it does not touch identical to the one before (0 of 921,600 pixels differ). Outlines change only Overlook's outlined units (1,971 pixels, 0.21%); decals change Overlook and Hall only at the decals, plus their glow's bloom within 2/255; the fog of war changes Overlook only. Outlines also checked with SMAA and with no anti-aliasing (`out/captures/v8-outline-aa`).
  - Debug validation (`out/captures/v8-decal`, `v8-mask`): no errors. One informational message appears twice at start-up, that the lit vertex program writes an output the lit fragment program does not read; it predates V8 (logs of 2026-11-30 show it) and is listed in TODO's open row.
  - Not checked: live shader reload of `Outline.frag.hlsl`, `OutlineRows.comp.hlsl` (now `OutlineEdges.comp.hlsl`) and the new `Decals.hlsli` include while running (they compile and pass the interface checks at start-up).

### V10 — Plan (2026-12-05)

Owner decisions for V10 (TODO.md, V10 Q1–Q3): the quality tiers set the sun's shadow resolution and distance, the ambient occlusion resolution, the bloom steps and the local lights' shadow count and softness, with anti-aliasing a separate setting (Q1); the engine reads, sets and saves them, games build their menus, and Shift+F7 cycles tiers for testing (Q2); Nsight Graphics is downloaded for GPU traces (Q3). Steps, in order:

1. **Code quality batch D** from TODO's V10 row, before the features, as in V7 and V8.
2. **Outline trim.** The row pass and the column search load each group's texels once into shared memory and run only over the outlined objects' screen rectangle; target about 0.1 ms in Overlook (0.5 ms now), with captures within tolerance of V8's.
3. **Quality settings (T15).** Low, medium and high as decided; switched at runtime by rebuilding the render graph; saved in the player's profile (FD-33); `--quality` for benchmarks; anti-aliasing (TAA, SMAA, none) as its own setting. Medium within 8.3 ms on slow frames.
4. **Debug views and timing (T14).** F7 adds roughness, metallic and overdraw; GPU time per pass on screen in the developer overlay.
5. **V9's open items.** The sharpening slider and a history reset on camera cuts.
6. **Lighting guide** for designers: real-world units, typical values and every component's range.
7. **Measurements.** The second-queue trial for the compute passes (kept only if it measures), the CPU preparation time split by stage (CQ2-RFRAME-04), and the Nsight trace of the depth pass (CQ2-RLOOK-03 step 2).
8. **Exit check (section 9).** Every budget and the 50k benchmark; the live reload of every new shader; Debug validation clean, the informational location-6 message removed; the glTF samples against their reference renders; the captures rebaselined for the owner's review.
9. **Joint review** (V-G).

### V10 — Code quality batch D (2026-12-05)

Step 1 of the plan, before the features, as in V7 and V8 (TODO's tracking table, the V10 row). Delegated choices are marked; the one players can see is named for the joint review.

- **Fatal errors in player builds (CQ2-CORE-03, CQ2-CORE-04 step 1).** In a player build, an error that ends the game (FD-06's fatal tier) now goes through the crash handler: the player gets the C3 message naming the report folder, and the report holds a dump and the log, with the last 32 warnings and errors listed before the crash line. Development runs still log the error and return 1. *Delegated, player-visible, for the joint review.* The dump shows the catch rather than the throw site, because the user-data saving (FD-33) has to unwind first; the logged message names the cause. Checked with a throwaway player folder that has no shaders: the report folder, a 233 KB dump, the log with the problem list and the message box all appeared.
- **Crash handler (CQ2-BLD-07).** The comments now say what it does: the writer allocates, so a crash that holds the heap lock waits for the timeout; only a writer in another process would fix that, and none is planned. The report-name attempts and the writer's stack size are named, and the message box cannot throw out of the handler. ReleaseDesign.md R2 is corrected to match.
- **Windows backend (CQ2-BLD-08, -09).** `WIN32_LEAN_AND_MEAN` and `NOMINMAX` are set once in CMake for the Windows folder instead of in eight files. One `ThrowWindowsError`/`ThrowLastError` (`Win32Error.hpp`) replaces five ways of writing that throw. `InstallCrashHandler` returns nothing; the platform capability decides the log line. The platform check matches header names in any letter case, covers many more OS headers and the `VK_USE_PLATFORM_*` macros, and was shown to catch all 11 bad lines planted in a scratch copy (rule 13).
- **One CPU budget and the memory types (CQ2-RFRAME-04 step 1, CQ2-RRES-10 step 1).** Section 9 now states the one CPU budget, and the two records that quoted others point to it. Start-up logs the memory type each kind of allocation lands in: device memory is type 1 (heap 0, on the GPU); the upload ring and the readbacks are type 3 (heap 1, system memory, coherent and not cached). So the per-frame records cross PCIe, as CQ2-RFRAME-04 assumed; its per-stage CPU split is measured in step 7.
- **Static frames (CQ2-RFRAME-03 steps 1-2).** A view's descriptor sets are written again only when one of its buffers was replaced since they were last written for that frame slot, and the readback is recorded only on frames whose metrics are read. The slot's upload ring counts as replaced whenever the ring's `Begin` says so: the first version guessed that from a change in its size, which missed the swapchain rebuild that empties every ring and brings it back at the same size, so after a resize the culling passes read a destroyed buffer. The repaired live check caught it (Debug validation, about 20 errors after the first resize).
- **Shared shadow atlases (CQ2-RRES-12).** The render graph can keep one image across frame slots (`ImageDesc::Shared`): its first use each frame waits for the previous frame's last use, and it cannot be read as the previous frame's image. Both shadow atlases use it, about 117 MB less video memory by their sizes; the A/B measurement is in step 7.
- **`DrawFrameWithView` (CQ2-RFRAME-06 item 1).** Exposure adaptation, the temporal jitter and the shader-reload report are functions of their own.
- **Lighting falls back by part (CQ2-RLOOK-18 steps 2-3, CQ2-CORE-01 step 2; rule 12).** The private `SceneLightingBuild` holds `MakeLocalLight` and `LookFromCamera`. A bad sun or sky (a zero direction included) replaces only the sun and sky; a bad exposure or look replaces only those; a bad local light is left out alone. Each problem is logged once until it changes, nothing throws per frame, and no authored value is clamped. Checked on a copy of Hall with a zero sun direction, contrast 9 and a light at −5 lm: three warnings, one each, no errors, and a clean exit.
- **Job system (CQ2-CORE-05 steps 1-3, CQ2-GP-03 step 1, done here because these files were edited).** A `ParallelFor` batch outlives its last wake-up, and a failed queue push runs the work on the caller; see [JobSystemDesign.md](JobSystemDesign.md#what-is-built). *Delegated:* Jolt's job callbacks are `noexcept` without a rollback, because Jolt has no way to refuse a job; running out of memory there ends in the crash report.
- **Sample tools and benchmark (CQ2-GAME-04, -03, -01 steps 1-2, -09, -02 step 1; CQ2-BLD-06 step 4).** SamplesTool reads the benchmark sizes, the options and the scene commands from tables, and the benchmark and Hall generators are split into named parts; every regenerated scene matches the old output once entity IDs are replaced by names. Rotators and doors are systems of their own that write only what moved, so objects at rest stamp no change ticks, and the angle wrap gives the same bits as before. (The rotators' way of writing only what moved cost 1.66 ms at 50k and broke the CPU budget; step 7 changed them back to one mutable view: [record](#v10--measurements-2026-12-06).) *Delegated:* doors run after rotators, so the goal check sees a door's progress one frame later, which no one can see. The benchmark's reload edit now changes `Rotators.cpp`. EcsBenchmark's rows say "single-threaded" and "pre-M1 pattern" (ECSDesign.md). The live check's `live()` is split by case group and the benchmark's `main()` by mode, with no change in what they do. The system time at 50k (CQ2-GAME-01 step 3) is measured in step 7.
- **Comment (CQ2-DATA-08 step 3).** `LocalLightComponent.hpp` points to this note for how many shadowed lights draw, instead of a number.

Moved within V10: CQ2-RFRAME-04 step 2's per-stage split, CQ2-RRES-12's A/B, CQ2-CORE-05 step 4 (the spin A/B) and CQ2-GAME-01 steps 3-4 to step 7; CQ2-RLOOK-09 step 4 to step 3 (its margins follow the filter each tier selects); CQ2-RLOOK-18 step 4 and CQ2-ASSET-14 step 2 to step 6 (the lighting guide); CQ2-RLOOK-03 steps 2-4 wait for the owner to install Nsight; CQ2-RFRAME-04 step 3 only if step 7 shows the copy matters.

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass, the determinism check included.
- The forced fatal error in a player folder and the lighting fallback on a Hall copy, as above.
- Every regenerated sample and benchmark scene matches its old output (entity IDs replaced by names).
- The benchmark's reload check (500 meshes, Release): the edit to `Rotators.cpp` doubles the speed from 0.65 to 1.30 rad/s on the first new frame, with the pose kept and the scene not replaced.
- Two broken checks repaired on the owner's yes (2026-12-05). The live check's scene-stride case looked for `uint Padding;`, which V8 renamed; it now anchors on the object record's name. The Raven3DSmoke program had not compiled since 2026-11-27: it now calls the render world's `Sync` as the engine does, its UI stand-in has `Localize`, it opens the game module as a development host does (a copy per load, since without automatic builds a module loads in place and stays locked, AA2-HR-05), and its source list gains `SceneLightingBuild.cpp`.
- The smoke (Debug, validation on) passes: the Puzzle's two switches activate, `Doors.cpp` logs "Gate opened", the goal completes, and the Collection and game-module reload cases pass.
- The live check (Debug) runs every case to the end: shader, header, vertex and compute reloads and rejections, the F7 views, game, scene, PNG, FBX and material reloads. It found the ring defect above. It still fails its end-of-run log scan on one line only, the informational location-6 notice already open in TODO, which step 8 removes; until then its validated TAA and SMAA runs do not start.

### V10 — Outline trim (2026-12-05)

Step 2 of the plan. V8's outlines cost about 0.5 ms in Overlook because the row pass and the output pass's column search each read 17 texels a pixel over the whole screen.

- **One edge pass in tiles.** "Outline edges" (`OutlineEdges.comp.hlsl`) replaces "Outline rows" and the column search. Each group of 16 × 16 threads loads its tile and an 8-pixel border (32 × 32 texels) into group-shared memory once, runs the row step and then the column step there, and writes each pixel's line to an RGBA8 image: the display color and the coverage. The distance and coverage are computed exactly as before. The tile size is `RAVEN_OUTLINE_TILE` (`Raven/Limits.hlsli`).
- **Empty tiles skip.** A tile with no outlined pixel in reach writes only its texel in a tiles image (one texel per tile, 0) and stops after the load. The output pass reads that texel and reads the lines image only where the tile has lines. *Delegated:* the skip comes from the image itself rather than the plan's screen rectangle of the outlined objects, which would have needed CPU bookkeeping and a change to `Cull.comp`; the result is the same for the tiles that hold no line.
- **Cost (Release, minimum-spec laptop, 2560 × 1440, Overlook, three runs each, same build otherwise).** The edge pass reads 0.10 ms in a typical frame (p50) and 0.11–0.13 ms on slow frames (p95), down from the row pass's 0.26–0.29 ms and 0.59–2.01 ms. The output pass reads 0.18 ms typical and 0.19 ms on slow frames, down from 0.38–0.40 ms and 0.82–1.08 ms. Taking V8's 0.13 ms output pass without outlines, outlines now cost about 0.17 ms in all (0.02 drawing the outline image, 0.10 for the edges, about 0.05 in the output pass), against about 0.5 ms before. The whole frame's GPU time went from 4.44–5.12 ms to 4.01–4.36 ms typical. *Delegated:* this stops above the plan's 0.1 ms target; what is left is mostly the empty tiles' loads, four texels a pixel, which a screen rectangle would cut if a later budget needs it. Every section 9 budget holds.
- **Look.** The 8 comparison captures match the ones taken just before (all 8 within tolerance; 7 identical, Overlook with 119 pixels 1/255 apart, from storing the coverage in 8 bits).

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass.
- Debug Overlook under validation, synchronization included, with TAA, SMAA and no anti-aliasing: no message beyond the known location-6 notice.
- Not checked: live reload of `OutlineEdges.comp.hlsl` while running (it compiles and passes the interface check at start-up); step 8 checks every new shader's live reload.

### V10 — Quality settings (2026-12-05)

Step 3 of the plan, as decided in V10 Q1 and Q2 (T15).

- **The tiers** (`Private/Renderer/QualityTiers.hpp`). *Delegated:* the values; the owner chose what the tiers change.

  | Setting | High | Medium | Low |
  | --- | --- | --- | --- |
  | Sun cascades | 4 | 4 | 2 |
  | Texels per cascade | 2048 | 1024 | 1024 |
  | Sun shadow distance | 150 m | 100 m | 100 m |
  | Ambient occlusion size | half | half | quarter |
  | Bloom levels | 6 | 5 | 4 |
  | Local lights with shadows | 8 | 4 | 2 |
  | Local shadow edges | soft (3 × 3) | soft (3 × 3) | hard (one bilinear lookup) |

  High is the look of every record before this one. The local shadow atlas holds only as many rows as the tier's shadowed lights need; anti-aliasing stays a separate setting.
- **How games use it.** `GameServices::GetGraphicsSettings` and `SetGraphicsSettings` read and set `GraphicsSettings { Quality, Smoothing }` (`Raven/Renderer/RendererConfig.hpp`; V10 step 5 adds `Sharpening`). Setting it applies it at once; once a frame has been shown with it, it is saved in the player's profile, in the user-data file `Graphics` (`GraphicsSettingsRecord`, text form, FD-33). At start-up the saved settings apply, except a value the command line names: `--quality low|medium|high` and `--anti-aliasing taa|smaa|none` win for that run and are not saved. Shift+F7 cycles low, medium and high for testing and does not save. The benchmark script takes `--quality` for both modes; the comparison captures pin `--quality high --anti-aliasing taa`, so a saved profile cannot change them.
- **Settings the GPU cannot build (added 2026-12-22, review VKDEV-1).** If building the frame renderer fails after a change, the engine logs a warning, goes back to the settings it last built and builds once more; a menu reads the result with `GetGraphicsSettings`. Nothing is saved, so the next start does not fail the same way. A saved choice that no longer builds falls back at each start and stays in the profile. This undoes a choice that failed; it never picks a lower tier. Host memory exhaustion, a lost device, engine errors, and a failure with no earlier settings to go back to stay fatal (FD-06).
- **Switching at runtime.** A change waits for the device to go idle and rebuilds the frame renderer (its render graph and targets) on the next frame, keeping the pipelines and the swapchain. Only an anti-aliasing change also rebuilds the pipelines, because the output pipelines differ by it. TAA's history restarts after a switch.
- **Shadow margins (CQ2-RLOOK-09 step 4).** *Delegated:* the margins stay sized for the wider, soft filter, so they hold for both. The hard filter clamps with its own reach, `RAVEN_SHADOW_HARD_FILTER_REACH` (one texel).
- **Not done: CQ2-CORE-11 steps 0-3.** `Application::Run` gained only a record registration and a key. *Delegated:* its restructure waits for the next substantive change to `Run`, as TODO's "next edit" row says.

Cost (Release, minimum-spec laptop, 2560 × 1440, TAA, three runs per tier; GPU time in a typical frame (p50) / on slow frames (p95)):

| Tier | Overlook | Hall |
| --- | --- | --- |
| High | 4.26–4.59 / 5.00–5.59 ms | 4.84–5.25 / 6.11–6.30 ms |
| Medium | 4.04–4.29 / 4.63–4.85 ms | 4.46–4.67 / 5.63–5.78 ms |
| Low | 3.10–3.24 / 3.35–3.44 ms | 3.15–3.27 / 3.25–3.52 ms |

Medium holds its 8.3 ms budget and high its 16.6 ms. Low runs at the display's 165 FPS limit, where the GPU may lower its clocks, so its numbers are an upper bound. Per pass, high to medium to low: Overlook's sun shadows 0.39, 0.14, 0.09 ms; its ambient occlusion (trace and blur) 0.33, 0.33, 0.09 ms; Hall's local shadows 0.13, 0.08, 0.04 ms; Hall's scene pass 3.1, 2.8, 2.1 ms. Bloom reads 0.27, 0.27, 0.25 ms: fewer levels save almost nothing, because most of bloom's cost is its first, half-size level. Evidence: `out/benchmark-showcase-xefbe6n2` (high), `-ko5hckuc` (medium), `-eb29ho07` (low, with the 100 m reach).

Look (captures of Hall and Overlook per tier, `out/captures/v10-quality-*`; `Compare-Captures.py capture --quality` takes the tier):

- High: all 8 captures identical to step 2's (0 pixels differ).
- Medium: shadows a little softer; in Hall, the walls behind the far pillars catch light from the lights that no longer cast shadows.
- Low: at first, with a 60 m shadow distance, Overlook's sun shadows almost disappeared, because the ground is farther than that from its raised camera. A tier must keep the sun's shadows for the target genres' raised cameras, so low now reaches 100 m like medium, with two cascades at 1024 texels (fixed on the owner's yes, 2026-12-05). The low captures now show the towers' and buildings' shadows; the measurements above are with the fix. The cascade debug view tinted the ground beyond the last of two cascades like a third cascade; it now shows white beyond the last cascade, however many the tier draws.

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass.
- Debug Overlook under validation, synchronization included, four runs:
  - a saved medium-and-SMAA profile applied at start-up, then Shift+F7 through high, low and medium, rebuilding each time;
  - `--quality low --anti-aliasing taa` ignored the saved profile;
  - `--quality high` alone kept the saved SMAA;
  - no anti-aliasing with Shift+F7.

  No message beyond the known location-6 notice, the Debug fixed-step drop, and the bindless overflow below.
- **Found and fixed (pre-existing since V8 at the latest; fixed on the owner's yes, 2026-12-05):** with SMAA on, from start-up, the log warned that the bindless engine textures were full (64 elements), so later engine textures drew white. The render graph's images (a sampled and a storage element each), SMAA's lookup textures, the environment maps and the glyph pages share `VulkanTextureDescriptors::EngineReserve`. Step 2's tiles image likely tipped SMAA over; it already showed in step 2's SMAA validation log, which the check script missed because it did not scan warnings. The reserve is now 256 of the 4,096 elements, and a validated Debug Overlook run with SMAA through low, medium and high logs no warning beyond the Debug fixed-step drop. The live check (`Test-Windows3DLive.py`) now fails on any engine warning except the fixed-step drop, and the 3D smoke (`Test-Windows3D.ps1`) on any error or warning line. The 3D smoke kept its scan, because its probe warns on purpose about a parent without a transform; the live check's main run also warns on purpose (shader reload failures), so only its validated runs fail on warnings. Both checks pass except for the known location-6 notice, which still stops the live check's main run until step 8.
- Not checked: saving through a game's own menu (no sample has one; the profile path was exercised by a written file); live reload of the changed shaders (step 8).

### V10 — Debug views and timing (2026-12-06)

Step 4 of the plan (T14). F7 now cycles shaded, unlit, normals, wireframe, shadow cascades, ambient occlusion, roughness, metallic and overdraw; Ctrl+F7 shows the GPU time of each pass.

- **Roughness and metallic.** They draw with the shaded pipelines, like the cascade and ambient occlusion views, through the frame uniform's debug word (3 and 4): `RavenShade` returns the surface's value after its maps and decals, before the shading's lower roughness limit. Unlit materials keep their own color.
- **Values shown as they are.** The output pass has a third mode beside the camera's look (`RAVEN_SHOW_*`, `Raven/Limits.hlsli`): the ambient occlusion, roughness and metallic views show the value itself, 0 black, 1 white and 0.5 the display's middle grey, without the tone curve, bloom, outlines or the sky. Before, the ambient occlusion view went through the camera's look, which bent its greys; that view looks different now and nothing else does.
- **Overdraw.** *Delegated:* the view counts how many times each pixel is shaded, each surface drawn with its own depth test after the depth prepass: opaque meshes once, cut-out meshes and sprites where they pass, and blended sprites once per layer in front of the opaque scene. The depth prepass, the shadow passes, the sky and the developer lines are not counted. A count without depth testing, as some engines' scene views show, would count every hidden layer, and every closed mesh twice, since meshes draw both faces; with the depth prepass those layers cost no shading here. The output pass shows the count on a scale, black for none, then blue, green, yellow and orange for one to four, red for five to seven and white for eight or more, and the developer overlay shows the scale while the view is on.
  - Built from the existing programs: specialization constant 1 in `Color.frag.hlsl` and `Sprite.frag.hlsl` makes each fragment add one, after the cut-out discard, and `VulkanColorPipeline::Desc::Overdraw` keeps the mode's depth test with additive blending and no motion. The lit pipelines gain `Overdraw` and `OverdrawCutout`, the sprite pipelines three, all rebuilt with their programs' reloads. Every mesh counts on the engine's vertex program, as in the other debug views, so a material's vertex offset is not shown.
- **GPU time per pass.** Ctrl+F7 (`ToggleGpuTiming` in the developer context) shows a panel at the bottom right: for each render-graph pass, its typical time (the median) and its time on slow frames (the 95th percentile) over the last second, refreshed twice a second, with the whole frame last. A pass the driver gave no time for in that second shows a dash for both numbers. A "Scene:" line above the passes names the size the scene renders at, once a frame has reported one. While it is shown every frame is timed, as in a frame trace. The pass names come from `VulkanContext::GetPassNames`.
- **Code quality with it** (*delegated*, scheduled for the next change to `Application::Run`, TODO's "next edit" row):
  - CQ2-CORE-11 steps 0-3: `GameSession::Extract` holds the render-world sync; `Core/DeterminismCheck.*` holds the determinism check; `Core/FrameTrace.cpp` holds the frame metrics and the trace writers; `Core/DeveloperOverlay.*` holds the UI preview's state, the diagnostics panel and the timing panel. `Application.cpp` went from 868 to 548 lines and `Run` from about 495 to 418; step 4 stays with AA2-CORE-02.
  - CQ2-RFRAME-02 step 4: one column table drives the frame trace's header and rows.
  - CQ2-CORE-09: the usage line lists `--determinism-check`; `Application.hpp` points to the developer key list instead of copying it; `SeedFromOs` replaces the two copies of the OS seed and `IdStreamSalt` names the ID salt; `SetSimulationPaused` cannot throw from its log line; the dead `GameModule::GetLastError`, `GameSession::GetSimulationSeed` and `UserDataService::GetRoot` are gone, and `GameSession.cpp` no longer includes `DrawChecks.hpp`. The other includes the finding named are used by today's code.

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass, the determinism check included; the smoke passes (its program now compiles `GameSession::Extract` too).
- Debug under validation, synchronization included, F7 through every view and Ctrl+F7, in Overlook, Materials and Gallery: no message beyond the Debug fixed-step drop. Overlook has no cut-out or blended surfaces and counts one everywhere; Gallery's stacked sprites count two and three; Materials' sphere rows ramp from black to white in both value views, with the metal car white in the metallic view. The timing panel lists all 16 of Overlook's TAA passes and the whole frame (4.07 ms typical in Debug at 1280 × 720).
- The live check (Debug) runs every case to the end, the nine F7 views included, each a changed screenshot. As before this step, it fails its end-of-run log scan only on the location-6 notice, which appears as often as in the two previous runs; step 8 removes it.
- Not checked: the reload of `Sprite.frag.hlsl` and `ToneMap.frag.hlsl` while running (they compile and pass the interface checks at start-up; the live check reloads the lit programs, `Color.frag.hlsl` among them).
- The frame trace from the new writer (Release, Overlook): the same 62-column header as step 3's benchmark traces, the same value formats, and the systems and reload records beside it.

### V10 — Sharpening and camera cuts (2026-12-06)

Step 5 of the plan: V9's two open items.

- **Sharpening.** A player setting beside the anti-aliasing: `GraphicsSettings::Sharpening`, 0 for none to 1 the most, saved in the profile with the rest (`GraphicsSettingsRecord` gains the field; an older profile without it takes the default, FD-16) and `--sharpening <0-1>` for one run. It applies only with TAA, which softens the image a little; SMAA and no anti-aliasing are not sharpened. A change of sharpening alone takes effect on the next frame without rebuilding the renderer.
  - *Delegated:* how. Contrast-adaptive sharpening after AMD's CAS (Lottes), written for Raven in the output pass before bloom and the look: the four nearest pixels are subtracted with a weight that falls where the neighbourhood already spans much of the range, so strong edges get no halos while soft detail regains contrast. It works on colors squeezed by their luminance, c / (1 + luminance), and back, so HDR highlights do not ring. At 1 each neighbour weighs -1/5, CAS's strongest; 0.5 is gentler than CAS's weakest. It runs in the output pass because the TAA resolve's output is next frame's history, where sharpening would build up frame after frame. The value views and the overdraw view are not sharpened.
  - *Delegated, player-visible, for the joint review:* the default is 0.5. Compared at 3× on settled frames of Overlook and Hall: 0.25 is hard to tell from none, 0.5 is clearly crisper without grain, and 1 brings out the rug's texture grain in Hall.
  - The capture comparison and the benchmark script pin `--sharpening 0.5` (the benchmark takes `--sharpening`), so a saved profile cannot change them. Every TAA capture now differs from its reference by the sharpening; the references are rebaselined in step 8 as planned.
- **Camera cuts.** `CameraView::Cut` tells the renderer that a view does not follow the last one; TAA then starts again from this frame instead of blending the old view in (the history clipping limited that ghost to a frame or two). The game session marks a cut for a new or reloaded scene, for another active camera entity, and when a game calls `GameServices::CutCamera()` (a jump to another place, a cinematic's next shot). The Arena camera calls it when it jumps to the craft at a new run.
  - *Delegated:* cuts are marked, not guessed from how far the camera moved. A threshold would misfire for fast RTS camera pans, which TAA reprojects well, and miss small cuts between close shots; marking is what Unreal does (`bCameraCut`). Automatic exposure keeps adapting across a cut, as before.
- **Cost (Release, minimum-spec laptop, 2560 × 1440, three runs each, high, TAA).** The output pass reads 0.23–0.25 ms in a typical frame (p50) with sharpening at 0.5, against 0.16–0.18 ms at 0 in Overlook, and 0.17 against 0.11 ms in Hall: about 0.06–0.08 ms for four more texel reads a pixel. The whole frame's GPU time moved within run-to-run spread (Overlook 3.75–4.00 against 3.51–4.13 ms, Hall 4.69–5.07 against 4.21–4.77 ms). Evidence: `out/benchmark-showcase-llwuf_hn` (0) and `-r66svsgz` (0.5).

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass, the determinism check included; the smoke passes.
- Debug under validation, synchronization included, F7 through every view and Ctrl+F7, in Overlook, Hall and Gallery with TAA and the default sharpening: no message.
- With a temporary log line in the TAA pass (removed afterwards), Release: F4 to the next scene and F3's restart each restarted the history once, Arena's Shift+F8 restart once, and nothing else did.
- Not checked: `CutCamera` alone, since Arena's jump falls on the same frame as its scene restart; a sharpening change through a game's menu (no sample has one; the path is the same `SetGraphicsSettings`, which Shift+F7 exercises for tiers); live reload of the changed output shader (step 8).

### V10 — Lighting guide (2026-12-06)

Step 6 of the plan: [LightingGuide.md](LightingGuide.md), for designers. It holds the four units and how exposure relates to them (the light-meter rule EV100 = log2(lux / 2.5), and a table of how bright a glowing surface looks at each exposure), starting values for eight kinds of scene and nine kinds of local light, and every lighting value's range and default with what falls back when one is outside it (sun and sky, camera, local lights, fog, decals, materials, and the player's graphics settings).

- **CQ2-RLOOK-18 step 4** (list every range in the lighting guide): done. Each range was read from the code that checks it (`LightLimits`, `SceneLook::FindProblem`, `SceneLighting::FindSunAndSkyProblem`, `MakeLocalLight`, `GameSession::GatherFog` and `GatherDecals`, `MaterialFile.cpp`, `DecodeSky`). Writing the guide corrected three of its own first claims: a sky photograph that cannot be shown does not fall back to the computed sky (the sky is not drawn and `SkyLuminance` lights surfaces evenly); the computed sky does not use `SkyLuminance`; and a generated glTF material file cannot be edited by hand, because the import writes it again, so the guide says to give the part a material of its own.
- **Fixed with it:** the local-light and decal warnings, and `LightLimits`' comment, named MeshMaterials.md for the ranges, which it never listed; they now name the guide. `DecalComponent`'s comment said 50 to 500 cd/m² "shows at night", while MeshMaterials.md said 2 to 10; at night (EV 0) 50 is far too bright. Both now give the exposure table's values (about 2 at night, 300 in a lit interior, 70,000 in full sun). MeshMaterials.md's shadowed-light count names the quality tiers.
- **CQ2-ASSET-14 step 2, the largest sky photograph (owner, 2026-12-06: "8K wide, 256 MiB").** Before, a sky could be 16,384 pixels wide but its file at most 64 MiB, so most photographs above about 6K wide failed on file size, and a small 16K file needed about 3.8 GB to decode and 1 GiB of video memory. Now `Images::MaxSkyWidth` is 8,192 and `MaxSkyFileBytes` 256 MiB (`ImageSource.hpp`); the asset store reads `.hdr` files up to that size and every other asset up to 64 MiB as before. The decoder frees its float copy before the median's copy (CQ2-ASSET-14 step 1's aim; the copy itself stays, since the mean reads the luminance in place), and `DecodeAsset` moves the file's bytes into its result instead of copying them, which saves one file's size while any asset decodes.
  - Checked (Release, Hall's night sky replaced in the staged content by generated files, since a real 8K photograph is a download): an 8,192 × 4,096 sky in a 128 MiB uncompressed file loads and draws; its load peaks 0.84 GB above the 2K sky's (1.16 against 0.32 GB of working set, twice each; 0.96 GB before the two memory changes). A 16,384 × 8,192 file is refused with "16 to 8192 wide".
  - Found (pre-existing): a sky photograph that cannot be read in the first scene stops the engine from starting, as any unreadable asset of the start scene does; FD-06 would rather fall back with one warning. Fixed in step 7 ([record](#v10--measurements-2026-12-06)).

### V10 — Measurements (2026-12-06)

Step 7 of the plan. Release on the minimum-spec laptop at 2560 × 1440, high quality, TAA with sharpening 0.5. Each case ran three times for 8 s, the variants interleaved run by run, while CPU use and the GPU clock were sampled every 250 ms. Trial changes went only into each benchmark snapshot's copy of the source. The 50k field cases are the benchmark field with every object moving: "lit" has 256 local lights (all may cast shadows; the eight nearest in view do), "unlit" has none. Evidence: `out/benchmark-step7-s9fgbtkm` (current, unshared atlases, time-based spin), `-v4bgmchs` (second queue), `-qm6f0lew` (rotators), `-bsfznnzl` (both fixes, zero-axis trial).

Other programs on the laptop (Discord, a browser helper, Logitech's agent and processes the sampler could not open) kept the whole system 40–60% busy from the middle of each batch onward. Runs taken then are left out below. The lit field always ran with the system 20–30% busy, so the CPU comparisons use it.

- **The 50k CPU budget was broken by step 1, and is fixed.** In the lit field, CPU preparation read 3.81 ms in a typical frame (p50) and 4.52 ms on slow frames (p95), against the 3.5 ms budget (section 9). Most of it was the Samples rotator system, at 1.66 ms per frame. Step 1 had made it write only rotors that moved, through two component lookups per moving rotor, and each lookup is a call into the engine. It now writes through one mutable view, as the loop did before step 1. Rotators take 0.40 ms, and the lit field reads 2.61 ms typical and 2.93 ms on slow frames (2.89–3.18 ms across runs). The unlit field's one clean run reads 2.55 / 2.84 ms, beside M7's 2.59–2.65 ms on slow frames (M7 measured the wall layout, so this is close, not like for like).
  - *Delegated:* the mutable view marks every rotor changed. Only turning objects carry a rotor, so the only ones marked while still are switch-driven arms (two in the Puzzle). Their records are uploaded again each frame, which costs nothing measurable. A view that marks only what a system writes would need an engine API, which nothing else asks for yet.
- **Game system time (CQ2-GAME-01 steps 3-4).** Mean per frame from `frames.systems.csv`, with the fix: Rotators 0.40 ms with every object moving, 0.15 ms with one in five (before the fix: 1.66 and 0.36 ms). So the 0.5 ms the assessment quoted was in the right range for the app. Step 4 (skip axes that do not turn) was tried: 0.36–0.38 ms against 0.40, within run-to-run spread, so it is not built. The rest is the view's iteration and the writes.
- **CPU preparation by stage (CQ2-RFRAME-04 step 2).** Lit field, both fixes, frames of all three runs pooled, typical / slow frames: game code 0.40 / 0.54 ms; world transforms 0.87 / 1.05; other scene gathering 0.64 / 0.75; renderer prepare 0.02 / 0.03; record and submit 0.65 / 0.89, of which the copy of the frame's records into the upload ring is 0.39 / 0.57; physics 0.01; outside any stage 0.03 / 0.05; total 2.64 / 3.05. The copy has its own trace column now, `record_upload_ns` (part of `record_submit_ns`), and the benchmark reports it as `record_upload`. The 256 lights add little CPU: about 0.06–0.1 ms against the clean unlit run. V6's reading of 3.0–3.7 ms on slow frames is not reproduced; the old spin (below) slowed the main thread then too.
  - *Delegated:* CQ2-RFRAME-04 step 3 (copy the records once, from the render-world sync's workers into the ring) is not done now. The copy is about 15% of the frame's CPU, but the budget holds with 0.3–0.6 ms to spare, and the change is a new ring method plus a renderer seam, not a small fix. Its trigger: the 50k budget at risk again, or the next change to the render-world sync. Recorded in TODO's trigger row.
- **Spin before sleeping (CQ2-CORE-05 step 4).** Idle workers spun 4,000 PAUSE instructions, which take about 160 µs on the laptop's performance cores and 75 µs on its efficiency cores (a standalone timing), not the 10–20 µs the comment said. Against a time-based spin of 20 µs:
  - CPU use: 2.98 against 2.14 cores in the lit field, 2.30 against 1.60 with one object in five moving, 0.34 against 0.27 in Overlook. Hall is the same (0.12 cores).
  - Frame time and GPU: no change beyond run-to-run spread, and the GPU clock within 15 MHz (the GPU is held by its power limit, 85–97 W, either way).
  - The main thread was faster with the short spin: Rotators read 1.38 against 1.66 ms. Spinning workers share physical cores with the main thread, and each spin takes their hyper-threading partner's time.
  - *Delegated:* adopted. `JobSystem` spins for 20 µs of clock time, reading the clock every eight PAUSEs ([JobSystemDesign.md](JobSystemDesign.md#measurements)). With both fixes the lit field uses 1.99 cores.
- **Shared shadow atlases (CQ2-RRES-12).** Kept. Making them one per frame slot again (a trial) took 112 MiB more video memory: 591 against 479 MiB in the lit field, 662 against 550 in Hall, 610 against 498 in Overlook. Shadow GPU time was unchanged (0.81 against 0.79 ms in the field).
- **Second queue for the compute passes: not built** (*delegated*). Ambient occlusion and its blur are the only compute long enough to matter: 0.30 ms in the field, 0.42 in Hall, 0.58 in Overlook. They need the camera's depth, and the only drawing they could overlap is the shadows, which run before the depth pass. The trial moved depth and ambient occlusion ahead of the shadows on the one queue, timing the whole frame only. The GPU frame read 4.89 against 4.65 ms in Hall, 3.94 against 3.74 in Overlook and 9.75 against 9.88 in the field (within spread). So no overlap appeared, and the reorder alone cost 0.2 ms in both showcases. A second queue's best case (0.2–0.4 ms, the shorter of the two) would mostly pay for that reorder, before its semaphores and queue ownership transfers. Revisit with a GPU trace if a later feature adds long compute work.
- **What per-pass timing costs.** Timing only the whole frame against every pass: 4.65 against 4.63 ms in Hall, 3.74 against 3.78 in Overlook, 9.88 against 9.94 in the field. At most 0.05 ms, so the per-pass timestamps do not hold the GPU back, and the Ctrl+F7 numbers and the trace's pass columns stand.
- **Depth pass trace (CQ2-RLOOK-03 step 2).** Not done: Nsight is downloaded but not installed, and installing it is the owner's step. The field's depth pass reads 2.3–2.6 ms. Steps 3-4 still wait for the trace.
- **Fixed with it: an unreadable asset in the start scene (FD-06).** Found in step 6: such an asset, a sky photograph included, stopped the engine from starting. A scene's assets load before it replaces the running one, so a broken file rejects the new scene and the running one stays (last-good recovery); the start scene has nothing to keep instead. Now the start scene loads its assets the same way, but one that cannot be loaded is logged once and skipped until the scene reloads (`Scene::TryUseAssetNow`), as references a game adds at runtime already were. Later scene loads stay strict.
  - *Delegated:* a skipped sky photograph behaves as the lighting guide already says for one that cannot be shown: the sky is not drawn and `SkyLuminance` lights surfaces evenly. The computed sky is not swapped in, so every failed photograph looks the same however it failed.

Checks (Windows, laptop):

- Debug and Release build with no warnings; all nine tests pass, the determinism check included; the smoke passes, including the Puzzle, whose gate opens only once the switch-driven arms have turned.
- Hall started with its night sky replaced by a 16,384-wide file (refused, "16 to 8192 wide"): one warning naming the file, the level loads and draws (frame 300 captured), and the original sky loads with no warning afterwards.
- Not checked: F3's restart of a start scene that holds a broken asset (the strict path keeps the running scene, unchanged code).

### V10 — Exit check (2026-12-06)

Step 8 of the plan: section 9's checklist on the minimum-spec laptop. Everything that failed and could be fixed now was fixed (owner, 2026-12-06: fix what need not wait for a later goal, then report). Probes were ignored scripts; the only tracked script change is the live check's environment.

- **Synchronization validation catches a deliberate hazard (CQ2-BLD-13 step 1, closed).** With `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true`, the setting the live check already used, a snapshot with the render graph's waits on earlier use deliberately removed reported 20 `SYNC-HAZARD` errors, none without the setting, and the real build none. So the setting works. Why V7's probe (2026-12-02), which removed other barriers, stayed silent is not known; with the layer now shown to catch a hazard, its clean runs count (rule 13). `VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC=true` judges hazards by what each shader actually reads and writes rather than by descriptor types, and found two real ones (below). `scripts/Test-Windows3DLive.py` sets both for its validated runs and clears them for the others.
- **Fixed: the bloom chain's upward passes** wrote mip levels the downward passes had written, behind a barrier that ordered only reads. It now orders writes too (`VulkanBloom::Record`).
- **Fixed: the GPU scene's upload barriers left out fragment programs**, which read the material records and parameter values: the barrier after the copies made them visible only to compute and vertex programs, and the barrier before them did not wait for the previous frame's fragment reads. Both include the fragment stage (`VulkanGpuScene::RecordCull`). Only the Puzzle showed it, whose switches change material values at runtime.
- **The location-6 notice is gone.** The lit vertex program writes the base-color element at location 6 (`RavenFragmentInput::Texture`, a stable field that the outline view and game material shaders read); the engine's own fragment programs that do not read it made the layer report that the output is not consumed, which Vulkan allows. DXC's `-fspv-preserve-interface` does not keep unread struct members, so the debug messenger drops that one message ID (`WARNING-Shader-OutputNotConsumed`, and its older name); an input that no vertex program writes is a different message and still reports. The messenger now prefixes each line with its message ID.
- **Fixed: a material with a shader line keeps its own maps** (found in V8). Its base-color, normal, ORM and emissive maps stay in the record's four texture slots, so `RavenGetSurface` and `RavenMaterialTexture` read the file's surface; the shader's named textures reach it only through its parameter block, as `RavenSample` always read them, and the render world keeps their leases in four slots of their own (`MaterialEntry::Textures` holds eight).
  - *Delegated:* no larger GPU record. The named textures were already in the parameter block; they only borrowed the map slots to stay resident. A shader that read its named textures through `RavenMaterialTexture` would now read the maps instead; no shader in the repository did, and the header documents the change.
  - Checked: the Puzzle floor (Stripes) with an emissive luminance alone glows evenly; with the UV grid as its emissive map the glow takes the grid's colors (256,651 of 921,600 pixels differ), where before the map was dropped and the two looked the same. Stripes and Wave name no maps, so they look as before.
- **Fixed: the outline shader could not reload.** V10 step 2 made the outline images rgba8, but the shared storage-image check still required rgba16f, so every save of `OutlineEdges.comp.hlsl` was refused as incompatible. A storage-image binding now names its format (`ShaderImageBinding::StorageFormat`), and the outline interface asks for rgba8. The live check's validated runs, which fail on any engine warning, would have caught it at start-up, but they had waited since V8 for the location-6 notice to go.
- **Every engine shader reloads live with last-good recovery** (an ignored probe in a disposable snapshot, Release): each of the 50 shader files under `Renderer/Shaders` (35 programs and every include) took a harmless edit, which published; a syntax error, which every dependent program rejected while the last good program kept drawing; and the original again, which published. Seven files needed a second pass with an edit that changes the compiled program, because the engine rightly publishes nothing when a save compiles to the same program (`ShaderLibrary::TakeReady`).
- **Validation is clean.** Release with synchronization validation and the shader-access analysis: all seven Samples scenes with TAA, SMAA and none, 20 s each, no message. Debug (the engine enables the layer): the same 21 runs through every F7 view and Ctrl+F7's timing overlay, no message. Only the fixed-step drop warning appears, which says that a validated frame was slow.
- **The live check passes in full** (Debug, `out/live3d-x64-debug-86c174d`): every reload and rejection case, then the validated TAA and SMAA runs, the first time those ran since V8.
- **Budgets (section 9; Release, minimum-spec laptop, 2560 × 1440, TAA with sharpening 0.5, three runs each).** Evidence: `out/benchmark-step7-4_r565iu` (the 50k field and both showcases at high), `out/benchmark-showcase-7anr4237`, `-yh25qdal` and `-9pum_uvg` (high, medium, low). An earlier field batch (`-obi3dtez`) ran beside a stray text search of mine that took a whole core, so its CPU numbers are left out; its GPU numbers agree.

  | Measure | Budget | Measured (slow frames, p95) |
  | --- | --- | --- |
  | Showcases, high | GPU ≤ 16.6 ms | Overlook 3.67–4.14 ms, Hall 4.43–5.27 ms |
  | Showcases, medium | GPU ≤ 8.3 ms | Overlook 3.60–3.78 ms, Hall 4.27–4.48 ms |
  | Showcases, low | (none) | Overlook 3.11–3.25 ms, Hall 3.31–3.47 ms |
  | 50k field, every object moving, 256 lights (8 shadowed), high | GPU ≤ 16.6 ms | 9.86–10.41 ms (typical 9.08–9.42) |
  | The same without lights | GPU ≤ 16.6 ms | 9.57–9.82 ms |
  | 50k field, CPU preparation | ≤ 3.5 ms; M7 2.59–2.65 | 2.97–3.06 ms with the lights, 2.80–2.81 ms without (typical 2.61–2.65 / 2.51–2.52); one in five moving 1.68–1.75 ms |
  | Shadows (sun cascades and local tiles) at 50k | ≤ 2.0 ms | 1.16–1.22 ms |
  | Ambient occlusion and its blur, TAA, bloom and output together | ≤ 2.0 ms | 1.13–1.19 ms in the field, 1.06–1.36 ms in Overlook, 1.17–1.26 ms in Hall |
  | A lighting, camera or sky edit visible | ≤ 1 s | 0.64 s for a scene edit, Debug, in the live check |

  The CPU budget's comparison with M7 is close rather than like for like (M7 measured the wall layout, step 7). Frame rates are held at the display's 165 Hz in both showcases at medium and low.
- **Captures rebaselined** (`out/captures/m8-v10-reference`, nine scenes at frame 0, 1280 × 720, high, TAA, sharpening 0.5; a second capture repeats every pixel). Against `v8-reference`, taken before V8's features, they gain bloom, decals, outlines, the screen mask and V10's sharpening. Against the last commit before this step (captured from a worktree, with the ignored `Content/External` models copied in), all nine are identical: today's fixes change no pixel. Side-by-side sheets for the owner's review are in `out/captures/m8-v10-review`.
- **Builds and tests:** the CI-equivalent check from a fresh clone of the step's commit (CMake 4.3.1): vendored libraries unmodified, platform code encapsulated, x64-debug, x64-release and x64-asan built with warnings as errors, CPU tests passing on all three. All nine tests pass in Debug, the determinism check included.
- **Not done:**
  - The glTF sample models against their published reference renders: the reference images are a download that waits for the owner's yes. For the joint review. *Done at the joint review (item 7).*
  - The Nsight trace of the depth pass (CQ2-RLOOK-03 steps 2-4): Nsight is downloaded but not installed; installing it needs the owner at the laptop. *Later, owner's decision at the joint review.*

### Joint review (2026-12-06)

Step 9 of the plan (V-G). The owner's answers, one item at a time:

1. **Captures** (`out/captures/m8-v10-reference`, review sheets in `out/captures/m8-v10-review`): accepted, then replaced: item 7 found that frame 0 lacked the sky's maps, and the owner accepted the rebaselined `out/captures/m8-v10-reference-2` (sheets in `out/captures/m8-v10-review-2`) the same day.
2. **Sharpening default:** 0.5 stays the default, and game developers set their own. Already open to them: `GameServices::SetGraphicsSettings` at runtime (a settings menu) and `--sharpening` for one run. Added: a project record, `graphics-defaults <low|medium|high> <taa|smaa|none> <sharpening 0-1>` ([SceneWorkflow.md](SceneWorkflow.md#project-data-and-asset-identity)), the game's starting settings. The order is engine default, then the project's record, then the player's saved choice, with the command line over all three for one run. *Delegated:* a record of the project rather than a game call at start, which would overwrite the player's saved choice on every launch; all three settings in one record, so a game that starts at medium or with SMAA needs nothing else; fixed for a session like `fixed-step` (an edit logs a warning and applies at the next start); `stage-player` and `upgrade-project` carry it.
   - Checked (Release, Samples, an ignored probe on the staged project): with `graphics-defaults medium smaa 0.25` the session starts at medium, SMAA, 0.25; `--quality high` changes only the tier; a saved profile of low, none, 0.1 replaces the record; `--sharpening 0.8` then changes only the sharpening. `stage-player` writes the line into the packaged project, and an unknown tier or a sharpening of 1.5 stops the start with the expected message. All nine tests pass in Debug and Release.
3. **Fatal errors in player builds** ([record](#v10--code-quality-batch-d-2026-12-05)): kept as built. The player gets the crash message that offers to open the report folder, with a dump and the log, as for a crash; development runs log the error and exit.
4. **A sky photograph that cannot load** ([record](#v10--measurements-2026-12-06)): kept as built. The sky is not drawn and `SkyLuminance` lights surfaces evenly, as while a photograph loads; the computed sky is not swapped in, so a broken file stays visible in testing and the author's brightness holds.
5. **Shader materials keep their own maps** ([record](#v10--exit-check-2026-12-06)): kept as built. A material file's maps stay in their slots and the shader's named textures have four of their own; a shader that read its named textures through `RavenMaterialTexture` now reads the maps.
6. **Delegated choices:** T1–T18 and every choice marked *Delegated* in the step records, confirmed as a batch, with T9's equirectangular maps in place of cube maps and spherical harmonics (V4) and the tiers' local-light shadows (V10 Q1).
7. **The glTF reference renders** (owner, 2026-12-06: download all six). Khronos's six screenshots for the four sample models, from `glTF-Sample-Assets` at the commit `FetchTestModels.py` pins (1.7 MB, each matching the repository's blob ID), are in the ignored `out/gltf-reference`; review sheet `out/captures/m8-v10-review-2/gltf-reference.png`. Compared by eye, since Khronos's viewer lights them with another environment: Metal-Rough Spheres matches, smooth metals mirroring the sky through rough ones to plain white plastic, with the debug views confirming roughness across the columns and metal down the rows; Flight Helmet and Sponza match in their materials and normal detail, under our sky's cooler light. Toy Car matches in its base materials, but three of the extensions it uses are not drawn: clearcoat (the paint's glossy top layer), sheen (the cloth under it) and transmission (its glass, and the helmet's lenses), so its paint is less glossy and its cloth flatter than Khronos's; the importer skips them without a message. They were not in M8's plan (V-E imports the core metallic-roughness model). Findings:
   - **Fixed: the first two frames after a scene loads were lit without the sky's maps.** The frame uniform is written before the frame records, and it named a slot's maps only once that slot had built them, so each slot's first frame (frames 0 and 1) fell back to the even `SkyLuminance` light, though its own Environment pass built the maps before the scene drew. Every lit scene flashed for two frames on start: Overlook's frames 0-1 differed from its settled image by 32.7/255 on average, Materials' reflections were missing. Now the uniform names the slot's maps whenever the sky has inputs (`VulkanEnvironment::GetShadingMaps`), and frame 0 differs from the settled image by 0.02/255 in Materials and 0.5/255 in Overlook (frames 0-2 measured against frame 38, no anti-aliasing).
   - Checked: Release with synchronization validation, Overlook, Hall, Materials, Gallery, Puzzle and Collection with TAA, SMAA and none, 20 s each: no validation message. Each run logged one or two fixed-step drops, because a game was running on the laptop at the same time; the exit check's clean sweep had none. All nine tests pass in Debug and Release.
   - **The captures showed that fallback.** Every reference was frame 0, so the captures accepted in item 1 had no sky reflections or sky-coloured fill in any lit scene. Rebaselined in `out/captures/m8-v10-reference-2` (a second capture repeats every pixel); every lit scene differs from `m8-v10-reference`, Overlook in 99.8% of its pixels. Old and new side by side: `out/captures/m8-v10-review-2`, for the owner.
   - Not a defect: Materials views Metal-Rough Spheres from behind, because glTF's front (+Z) imports as the engine's forward (+Y) and the scene's camera looks forward; and its two lowest rows and labels are below the floor. Sample layout only; left as accepted.
8. **The Nsight trace** (CQ2-RLOOK-03 steps 2-4): later (owner, 2026-12-06). Nothing waits on it: the depth pass is 2.3–2.5 ms of a 9.9–10.4 ms field frame against 16.6 ms, and a useful trace needs the laptop free of other GPU work. It stays open in TODO; Nsight Graphics is downloaded, and installing it needs the owner at the laptop.

### Render scale (2026-12-25, pull request)

A contributor's proposal, for the owner to accept or change. The scene can render with fewer pixels than the area it is shown in, and is scaled up to that area once.

- **Why now.** V-F lists temporal upscaling "(FSR 2/3 or a render scale)" with the trigger "GPU budget pressure, or a weaker minimum spec". The contributor reads the measurements below as GPU budget pressure. No frame budget is set for macOS, so this is a reading offered to the owner, not a decision the owner has made. Measured on a MacBook Pro (M4 Pro, 16 GPU cores) at 3840 × 2160 on a 60 Hz display (Release, high, TAA, FIFO, median of three runs):

  | Driver | Scene | Every pixel | Scale 0.75 (2880 × 1620) | Slow frame interval (p95), before / after |
  | --- | --- | --- | --- | --- |
  | MoltenVK | Overlook | 51.2 FPS | 59.8 FPS | 33.5 / 17.2 ms |
  | MoltenVK | Hall | 40.6 FPS | 59.8 FPS | 33.5 / 17.3 ms |
  | KosmicKrisp | Overlook | 50.7 FPS | 60.0 FPS | 33.5 / 17.4 ms |
  | KosmicKrisp | Hall | 42.9 FPS | 60.0 FPS | 33.5 / 17.3 ms |

  High is tuned for 2560 × 1440, and this display has 2.25 times those pixels. Rendering every pixel took 19.5 ms (Overlook) and 24.6 ms (Hall) of GPU time on MoltenVK against a 16.7 ms refresh, and a frame that misses a refresh waits for the next one. Before any render scale existed, smaller windows showed the same: 2880 × 1620 held 60 Hz on both drivers, and 3200 × 1800 fell to 57.7 FPS in Hall on KosmicKrisp.
- **Two sizes.** The scene area says where the scene is shown; the render size says how many pixels it has. Scene color, depth, motion, the TAA resolve, ambient occlusion, probe light, reflections, bloom and the outlined meshes follow the render size. SMAA's images, the outlines' lines and tiles, and the output follow the area. The camera jitter and the light clusters count rendered pixels; cameras, picking and the editor stay in display pixels.
- **One upscale, in the tone map.** The tone map reads the scene through the Catmull-Rom filter TAA uses for its history (`Resample.hlsli`), and sharpens (with TAA only, as before) from neighbours one display pixel away. The value and overdraw views take the nearest texel, because a filter would mix counts. Outline lines, UI and the developer panels are drawn at the display's own size. At scale 1 the shader reads texels directly, as it did before; the six reference captures stay within 1/255.
- **What was not taken.**
  - *Temporal upsampling* (resolving at the area's size) keeps more detail at low scales, but adds a full-size pass on machines that are short of GPU time, needs a longer jitter sequence, and leaves SMAA and no anti-aliasing without an upscale. It can still follow: once the resolved image has the area's size, the tone map's scale is 1.
  - *A smaller drawable* would also soften the UI, text and outlines, leaves the filter to the system, and exists only on macOS.
  - *A scaled viewport in full-size images* changes every pass that sizes itself from a texture, bleeds at the edge of the used part, and keeps the largest size's memory.
- **The setting.** `GraphicsSettings::RenderScale` is a share from 0.5 to 1 along each axis, or automatic, the default. It is saved with the player's other graphics settings; `--render-scale auto|<0.5-1>` sets it for one run. Automatic picks the largest twelfth, from 6/12 up, whose pixels fit 2560 × 1440, so that size and smaller ones render every pixel and 3840 × 2160 starts at 8/12. From there it follows what the display shows (next item). It is enabled per platform (`PlatformCapabilities::AutomaticRenderScale`), today only on macOS, where it was measured; elsewhere automatic renders every pixel. The log names the render size and the reason whenever it changes, and the frame trace and the GPU timing panel show it.
- **Holding the refresh rate.** The automatic scale moves one twelfth at a time, between 6/12 and 12/12, to keep the frame interval at a target: the longest of the display's refresh interval, the frame-rate cap's and the quality tier's (`RenderScaleController`, `Renderer/RenderScale.hpp`).
  - *What it measures.* The share of refreshes missed: the mean frame interval over the target, less one. A frame longer than four targets is a load or a window drag and is left out, and so are the 60 frames after a resize. A window counts only if at least half of it was spent in driver calls that can block (the timeline wait, image acquisition, the submit and the present); otherwise the CPU sets the frame rate, and fewer pixels would not help.
  - *Down.* One step when 2 seconds miss 10% or more, or 10 seconds miss more than 1%. At 3840 × 2160 every pixel missed 17% to 48%; among the smaller sizes, 10/12 missed 4.0% in Hall on KosmicKrisp and the sizes that held missed at most 0.5%. At 6/12 it logs once that a lower quality tier is the next step; it never changes the tier.
  - *Up.* Only as a trial, after 10 clean seconds. A step that fails its trial, or that held and then missed, is held back for 60 seconds, doubled with each failure up to 16 minutes, so the scale settles, and a step that keeps failing is tried at most seven times an hour. A step that passes 10 clean seconds clears its failures.
  - *When it starts again.* A change of the scene area's size, the tier, the anti-aliasing, the setting, the present mode or the refresh rate puts it back at the start. No step is saved. If the images of a step cannot be made, the scale goes back to the start and stays there.
  - *When it is off.* With Mailbox or Immediate, or a display that reports no refresh rate, automatic stays at its start. A fixed scale is never changed.
  - *Under a frame-rate cap* the wait for the cap is a sleep outside the driver. When that sleep takes more than half of the frame, the windows do not count and the scale stays where it is; an overloaded GPU still brings it down.
  - *Measured* (Hall, 3840 × 2160, 60 Hz, 150 seconds a run, judged over the 30 seconds after the first failed trial): KosmicKrisp held 9/12 and MoltenVK 10/12, where it is marginal: late in some runs 10/12 missed over 1%, and the scale went down to 9/12. The runs and their counts are in [MacOSBuild.md](MacOSBuild.md#apple-m4-pro-2026-12-25). In one MoltenVK run the GPU slowed down for some seconds, for a reason that was not found: 9/12 took 20 ms instead of 15 ms, the scale fell to 8/12, and 1.3% of the judged refreshes were missed. It was back at 9/12 a minute later, when the hold ended.
- **Why GPU time is not the signal.** A GPU lowers its clock when it has time to spare: with FIFO on MoltenVK the frame's GPU time stayed near 14 ms from 3200 × 1800 (14.8 ms in Hall) down to 1920 × 1080 (13.2 ms). It shows no headroom to raise the scale from, so a step up has to be tried.
- **Recorded defaults, for the owner to change.** Automatic is enabled on macOS only, until it is measured on Windows. The target is never above the rate the tier is designed for (high 60, medium 120), so a 120 Hz display does not take pixels from high quality. Low has no stated rate and takes medium's 120.
- **Not verified.** Chips other than the M4 Pro, and adaptive displays (ProMotion).
- **Changing it at runtime.** A change of the scale, or of the view rectangle, waits for the frames in flight and rebuilds only the render graph and its images. Pipelines, the measured exposure, the drawn depth range and GI's placement stay; TAA's history and the reflections' previous frame start again. If the images cannot be made, the frame renderer is rebuilt, and it goes back to the last settings that worked, as for the quality tiers.
- **Limits.** Sprites and debug lines are part of the scene, so they are scaled with it, and a debug line gets wider by one over the scale.
