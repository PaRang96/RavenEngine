# Mesh materials and scene lighting

> **Since M6A (2026-11-24):** this game lives in `Games/Samples` ([EngineModules.md](EngineModules.md#game-roots-m6a)), its components are game components (`Samples::...`), and scenes use the generic format ([SceneWorkflow.md](SceneWorkflow.md#scene-files)). Sections that name `SceneDocument`, `PerspectiveLevel`, `GameBindings` or `Private/Game` describe the layout before M6A.

Perspective and Gallery use the same imported-mesh, ECS, renderer and development reload path. F4 follows the project scene order, including Assemblies and Puzzle. F3 restarts the selected level in free-fly mode.

## Windows launch and live files

Build the host after adopting shared component, vertex and handle definitions. The [scene workflow](SceneWorkflow.md) provides complete Debug/Release commands and current source-root behavior.

~~~powershell
Set-Location -LiteralPath 'D:\RavenEngine'
& 'D:\RavenEngine\out\build\x64-debug\RavenEngine\RavenEngine.exe' 
~~~

The development run logs its configured absolute source paths and reads the active level under the game's `Games/Samples/Content/Levels`, independent of the working directory. A valid save restarts the attempt automatically. F3 still restarts manually; F4 follows the current family's scene records in `Content/Project.ravenproject`. Ordinary runs use executable-relative staged Content.

Material PNG and FBX workers follow acquired asset UUIDs and source paths from the project catalog. New supported assets and scenes can be added through files and metadata while the development host runs. Source replacements preserve existing runtime identities and game state; level values change by restarting the authored attempt. Compatible `Private/Game/RavenGame.cpp` body edits use the existing game watcher.

## Level records

Current 3D levels use the binary SceneDocument codec and [save/export workflow](InteractionGame.md). The text records below document legacy import through RavenSceneTool; the runtime does not parse them. A document without material assignments retains unlit white-texture defaults.

| Record | Fields |
| --- | --- |
| material | Unique name, `lit` or `unlit`, base RGBA in [0, 1], texture UUID or `-` |
| use-material | Mesh name, material name |
| lighting | Ambient RGB, world-space direction in which light travels, directional RGB |

Each mesh has at most one material assignment. Material and mesh records may appear in either order. Missing material names, wrong asset types, unknown asset IDs, missing texture files, invalid colors, zero light directions and unsupported transforms reject the candidate. Light colors are finite nonnegative linear RGB values. Defaults are ambient white, downward light direction and zero directional color.

~~~text
material painted lit 1 0.7 0.4 1 -
material grid lit 1 1 1 1 7a590cee-ec82-4a27-927f-860e64619c19
use-material cube painted
use-material floor grid
lighting 0.18 0.20 0.25  -0.3 0.4 -1  0.95 0.88 0.78
~~~

`Perspective.ravenscene` has three meshes. `Gallery.ravenscene` uses four meshes, different materials and lighting, and a reflected, nonuniform object scale. Both use the existing camera controller, beacon outcome, win cue and restart logic. G swaps geometry between the controlled mesh and beacon while their entity material values stay with their entities.

## Shared engine contracts

`MaterialComponent` retains base RGBA, a typed texture reference and a lit flag through `RAVEN_COMPONENT`. `LightingComponent` retains ambient RGB, light direction and directional RGB on a level-owned entity. Registry stores their copied fields under the existing retained-value policy. File-local material names resolve to those copied component settings. Texture UUIDs resolve through the project catalog and scene-owned AssetStore leases.

`SceneLighting` is the renderer's value snapshot. The CameraViewBuilder DrawFrame overload accepts it alongside a `RenderWorld`. Since M3, lit meshes come only from the render world, which mirrors `StaticMeshComponent`, `WorldTransformComponent` and `MaterialComponent`, and since M6B's B5 sprites do too (`SpriteComponent`). Each distinct material becomes a GPU material table entry naming a bindless texture element. A material without a texture uses element 0, the context's white texture. See [GpuDrivenDesign.md](GpuDrivenDesign.md). Texture and mesh ownership checks run before frame acquisition.

The mesh pass is opaque and writes depth. Its albedo is vertex RGB multiplied by material base RGB, mesh tint RGB and sampled texture RGB. Lit shading multiplies albedo by ambient RGB plus directional RGB times the clamped dot product of the normalized world normal and the opposite light direction. SRGB textures decode during sampling. The SRGB swapchain performs output encoding. The mesh pass outputs alpha 1.

ColorVertex retains its position and color fields and adds normal XYZ and UV, giving a 44-byte stride. Existing source aggregate initializers receive a +Z normal and zero UV defaults. The importer applies axis and unit conversion, transforms normals with the inverse transpose of the FBX geometry transform, normalizes them, and preserves winding under reflection. ufbx generates missing normals. Deduplication considers the full vertex tuple, preserving normal, UV and color seams. FBX V coordinates convert to the engine's image-top convention. Missing source UVs use (0, 1).

The renderer uses the model's inverse-transpose linear transform for normals, including nonuniform and reflected scale. A lit object whose transform is singular (for example a zero scale) or whose normal transform leaves the float range is hidden instead, because it rasterizes nothing; authored scenes still reject such transforms at load. Each fence-protected frame slot owns a reusable mesh-instance vertex buffer with a 176-byte record. The same prepared camera matrix drives culling and drawing. The sprite pipeline continues to use its own 80-byte instance layout.

## Resource lifetime and rejection

The asset cache keeps renderer-scoped mesh handles and texture objects stable. Each used PNG can have one settled-file worker. File workers parse immutable snapshots and publish only current candidates. Invalid images, meshes and levels preserve the last working result and report the path and cause.

Level creation resolves and validates references before replacing active entities. Old level cleanup destroys only owned entities. The audio service and asset cache serve both levels throughout switching and compatible DLL replacement. Mesh replacements retain their superseded buffers in the submitted frame slots until their fences complete. Texture replacement reuses the descriptor after its upload fence covers earlier queue use, then releases the old image resources. Scene leases release unused resources and stop workers; shared resources remain until their last owner leaves. Managed mesh/texture slots carry generations, and individual descriptor sets are safely retired and reused. Legacy renderer-created borrowed resources retain context lifetime. See [the current lifetime contract](SceneWorkflow.md#runtime-handles-and-gpu-retirement).

## Windows verification

Debug and Release builds and SPIR-V validation passed. Focused importer checks cover the shipped cube and sphere and an ASCII FBX fixture with generated normals, a UV seam, rotation, nonuniform scale and reflection. The imported normals agree with triangle winding. CPU checks verify normal orthogonality and singular-transform rejection.

A GPU reference check renders a known normal under nonuniform and mirrored transforms. Both presets produce center pixels 135, 63 and 135 for the three lighting cases, matching the expected linear lighting followed by SRGB encoding.

Native state checks cover copied material values across compatible DLL replacement, changed gameplay behavior, defaults for the previous level format, invalid materials and light settings, unknown texture IDs and missing texture files. After warming both levels, 24 switches create no buffers, images or descriptor sets. Traces cover repeated image and mesh replacement and return to zero live buffers, images, image views, samplers, graphics pipelines and descriptor pools at shutdown. Weak references verify that replaced mesh buffers survive their submitted frames and are released after the two frame slots complete.

Stock runs in both presets show live lighting, base-color, PNG, FBX and gameplay changes in one session. Bad level, PNG, FBX and C++ saves preserve working pixels, and corrected saves recover. Both beacon levels complete and play their cues. F3, F4, F6, standalone orbit, Courtyard, portrait resizing and minimize/restore pass native checks with Vulkan core and synchronization validation. Windows endpoint capture confirms one ascending cue from each level's completion.

Local probe sources, logs, traces, screenshots and capture-dependent timings are under ignored `out/validation/materials-lighting/`. Temporary gameplay, staged level, source PNG and source FBX edits were restored. Native macOS/Linux verification and tracked regression coverage remain open. Persistent catalog authoring and scoped resource release are now implemented and validated in the [scene workflow](SceneWorkflow.md); broader import dependencies and general scene serialization remain open.

## Physically based materials and real-world light (2026-11-30)

Since M8's V2 ([VisualQualityDesign.md](VisualQualityDesign.md#v2--physically-based-materials-2026-11-30)), lit surfaces use the glTF metallic-roughness model, and light uses real-world units:

- **Vertices:** `ColorVertex` is 60 bytes: a tangent with its bitangent sign follows the UV. Imported meshes get MikkTSpace tangents (glTF keeps its own when it has them).
- **Material file settings:** besides `base-color`, `texture base-color` and `lit`, a `.ravenmaterial` may set:
  - `texture normal`, `texture orm` (occlusion, roughness and metallic in red, green and blue) and `texture emissive`, each followed by `repeat` or `clamp`;
  - `metallic`, `roughness`, `normal-scale` and `occlusion-strength`;
  - `emissive <r> <g> <b>` with `emissive-luminance <cd/m²>`;
  - `uv-scale` and `uv-offset`;
  - `alpha-cutoff` for cut-out surfaces.

  See `Renderer/MaterialFile.hpp` for the full list.
- **Light units** (starting values and every range: [LightingGuide.md](LightingGuide.md)):
  - **Sun and sky:** `LightingComponent` sets the sun's direction, illuminance in lux and color temperature in kelvin, and the sky's luminance in cd/m² and temperature. Typical values are listed on `SceneLighting`.
  - **Exposure:** `CameraComponent::ExposureEv100` sets the exposure: about 15 in sunlight, 12 overcast, 7 indoors and 0 on a moonlit night.
- **Shading:** `Raven/Material.hlsli` (version 3) provides:
  - `RavenGetSurface`, which reads the material, its maps included. A material with a shader line keeps its base-color, normal, ORM and emissive maps; the shader's named textures are separate and read with `RavenSample` (since V10's exit check: before, they took the maps' places);
  - `RavenShade`, which lights it (GGX with height-correlated Smith visibility, Schlick Fresnel, Lambert diffuse and multiple-scattering compensation);
  - `RavenClipAlpha`.

  The sky lights every surface evenly until V4 makes it an environment. `RavenApplyLighting(input, albedo)` still works for older material shaders. Unlit materials keep their color as shown on screen, without exposure.
- **Checking (V10):** F7's *roughness* and *metallic* views show each lit surface's value after its maps and decals, black 0 and white 1 (0.5 is middle grey); unlit materials keep their own color there. The *overdraw* view counts how many times each pixel is shaded, from blue (once) through green, yellow and orange to red (5–7) and white (8 or more), with the scale on screen: opaque surfaces shade once after the depth prepass, so the higher counts come from cut-out leaves and blended sprites stacked in front of each other.

## Sun shadows (2026-11-30)

Since M8's V3 ([VisualQualityDesign.md](VisualQualityDesign.md#v3--sun-shadows-2026-11-30)), the sun casts shadows:

- **What casts:** every lit mesh, including cut-out materials, whose leaves cast leaf-shaped shadows. Material shaders with a vertex offset cast their moved shape. Sprites do not cast.
- **Per mesh:** `StaticMeshComponent::Shadows` is On (the default), Off (seen but casts no shadow, for a flame or bulb beside its own light, or small clutter) or Only (unseen but casts, for a cheap stand-in shadow of a detailed mesh). It applies to the sun and to local lights alike, as in Unreal, Unity and Godot.
- **Too small to cast:** a mesh whose box is under three texels of a shadow map, corner to corner, is left out of that map. So a pebble keeps its shadow near the camera and loses it far away, where the shadow would be a faint blur ([CrowdsDesign.md](CrowdsDesign.md#8-cr4-shadows-and-gi-for-a-crowd-built-2026-12-25)).
- **In bounced light, per mesh:** `StaticMeshComponent::Bounce` decides whether global illumination sees a mesh: whether it blocks bounced light, adds its colour to it and shows in glossy reflections. Auto (the default) means yes, except for animated units, whose walking would make the light around them jump. On always keeps it in, Off always leaves it out. Every mesh receives bounced light.
- **What receives:** `RavenShade` darkens the sun's share by `RavenSunShadow(position, normal)`; the sky's share is unaffected. A material shader that lights its own way may call `RavenSunShadow` with the world position and the geometric normal.
- **Range:** the shadow covers up to 150 m from the camera, fitted to the depth the camera actually draws, so a high camera spends its detail on the ground it sees. Beyond that, surfaces are fully lit.
- **Checking:** F7 includes a *shadow cascades* view that tints the four cascades red, green, blue and yellow.

## Motion and anti-aliasing (2026-11-30)

Since M8's temporal anti-aliasing ([VisualQualityDesign.md](VisualQualityDesign.md#v9--anti-aliasing-2026-11-30)), every scene surface also writes how far it moved on screen since the previous frame:

- **Material shaders need no change:** a shader still returns its color from `float4 PSMain(RavenFragmentInput input) : SV_Target0`. The engine compiles it inside a wrapper that renames it and adds the motion, so the entry point must keep that name and single parameter.
- **Engine programs** return `RavenSceneOutput` through `RavenOutput(input, color)`; `RavenMotion(input)` gives the motion alone.
- **New inputs:** `RavenFragmentInput` gained `PreviousClip` (location 9) and `Position` (`SV_Position`). Location 9 is therefore taken; a shader's own extra inputs would be rejected anyway, since the vertex program writes none.
- **Motion that is not known:** sprites and debug lines write `RavenCameraMotion`, and the resolve follows the camera through their depth. A material's vertex offset is not tracked: last frame's position takes this frame's offset.

## The sky (2026-11-30)

Since M8's V4 ([VisualQualityDesign.md](VisualQualityDesign.md#v4--sky-and-image-based-lighting-2026-11-30)), the sky is drawn behind the scene and lights it:

- **Computed sky (default):** without a photograph, the sky is a clear atmosphere computed for the scene's sun, so it follows the sun's direction, brightness and color: blue at noon, orange and dim at sunset. `SkyLuminance` does not change it.
- **Photograph:** set `LightingComponent::Sky` to a sky asset (`.hdr`). It is scaled so its mean luminance is `SkyLuminance` (cd/m²), and turned so its sun lies in the direction the scene's sun comes from; set the sun's height to match the photograph's.
- **What surfaces get:** reflections of the sky, blurred to each surface's roughness, and the sky's light from the directions each surface faces. The photograph's sun is left out of both, since the scene's sun casts that light and its shadow.
- **While a photograph loads,** the sky lights every surface evenly with `SkyLuminance` and `SkyTemperature`, as before V4, and is not drawn.

## Local lights (2026-11-30)

Since M8's V6 ([VisualQualityDesign.md](VisualQualityDesign.md#v6a--local-lights-without-shadows-2026-11-30)), an entity with a `LocalLightComponent` lights its surroundings, in real-world units:

- **Shape:** Point (torches, lamps, spells) or Sphere (a ball of `Radius` metres, with broader highlights) shine every way; Spot shines in a cone along the entity's +Y, full inside `InnerAngleRadians` and fading out by `OuterAngleRadians`; Rect is a `Width` x `Height` panel facing +Y, its width along +X (windows, screens, signs).
- **Strength and color:** `Lumens`, as printed on a bulb's box (a candle about 12, a household bulb 800, a car headlight 1,500); `Temperature` in kelvin (a torch about 1,900, a warm bulb 2,700, daylight 6,500). A spot's cone does not change its brightness.
- **Reach:** `Range` in metres; the light fades smoothly to nothing there, so a shorter range is cheaper and never shows an edge.
- **Shadows:** `CastShadows` makes the light cast them from every lit mesh, as the sun does. The nearest such lights in view draw shadows each frame (8 at high quality, 4 at medium, 2 at low); others light unshadowed. A rect casts as a wide cone (120 degrees) along its forward axis. Meshes right next to a light cast too, so set a flame or bulb mesh around or beside its own light to `Shadows` Off; a sphere light's shadow also starts at its radius.
- **Cost:** each pixel shades only the lights whose range reaches its part of the screen, up to 64; each shadowed point or sphere light draws the meshes in its range six times, a spot or rect once.

## Ambient occlusion and fog (2026-12-02)

Since M8's V7 ([VisualQualityDesign.md](VisualQualityDesign.md#v7--ambient-occlusion-and-height-fog-2026-12-02)):

- **Ambient occlusion** is automatic: creases, corners and the ground under objects receive less of the sky's light. It reaches about 1 m and darkens only ambient (sky) light, never the sun or local lights, which have shadows. Where a material has its own occlusion map, the darker of the two applies. F7's *ambient occlusion* view shows what each surface receives, white open and black closed. Cut-out materials (leaves) do not occlude, since they are not in the depth the effect reads.
- **Height fog** comes from a `FogComponent` on any entity; the first one in the scene applies:
  - `VisibilityMeters`: how far one sees through the fog at its base height (the distance where a dark object fades to 2% contrast): about 50 for thick fog, 1,000 for mist, 20,000 for haze. 1 to 1,000,000.
  - `BaseHeight`: where the fog is that thick, in metres; it thickens further below.
  - `HalvingHeight`: metres of height over which it thins by half: small keeps it in valleys, large makes a deep haze. 0.1 to 100,000.
  - `Albedo`: the share of light it scatters rather than absorbs, per channel, 0 to 1: near 1 for white mist, lower and tinted for smoke or dust.
  - `SunScattering`: how much it brightens around the sun, 0 (even) to 0.95 (a bright halo).
  - A value outside its range leaves the fog out with one log line; the rest of the lighting is unaffected.
- **What fog covers:** lit and unlit meshes and the sky. Sprites are not fogged, since world sprites often mark what the player must see (selection rings, health bars). The sun lights the fog without shadows, so fog inside a closed room still glows from the sun; give interiors no fog or a low one.
- **Shader authors:** `Raven/Material.hlsli`'s header lists the stable functions; `RavenShade` now includes ambient occlusion and fog. The shadow and local-light code moved to internal headers it includes (`Shadows.hlsli`, `LocalLights.hlsli`).

## Outlines, decals and the screen mask (2026-12-05)

Since M8's V8 ([VisualQualityDesign.md](VisualQualityDesign.md#v8--outlines-decals-and-the-screen-mask-2026-12-05)):

- **Outlines:** an `OutlineComponent` on an entity with a `StaticMeshComponent` draws a line of constant width on the screen around it, for selection, hover and interaction highlights:
  - `Color`: the line's color on the screen, after tone mapping (sRGB, 0 to 1), so it looks the same in daylight and at night.
  - `WidthPixels`: 1 to 8 pixels of the output.
  - `Visibility`: Visible outlines the parts the camera sees; Always outlines the whole object through whatever stands in front of it (a unit behind a building).
  - Outlined objects that touch on the screen share one outline, so a selected group reads as one shape. Sprites are not outlined.
- **Decals:** a `DecalComponent` projects a picture onto the lit surfaces inside its entity's box: one metre on each side around the entity, sized, turned and placed by its transform. A scale of (2, 2, 0.5) covers 2 x 2 m of ground and reaches 0.25 m above and below the entity; the picture faces down the box's -Z axis, its width along +X and its top toward +Y.
  - `Texture`: the picture; its alpha is the coverage. None projects the color evenly over the whole box.
  - `Color`: a linear RGB tint, 0 to 1, multiplied with the picture; A is the opacity, 0 to 1.
  - `EmissiveLuminance`: light the picture gives off where it covers, in cd/m² at full color, 0 up to 1,000,000,000. How bright it looks depends on the exposure: about 2 glows at night, 300 in a lit interior, 70,000 in full sun ([LightingGuide.md](LightingGuide.md#how-bright-a-glowing-surface-looks)).
  - `SortOrder`: where decals overlap, a higher order is drawn over a lower one.
  - Decals change the color of what they cover and add light; they do not change its shape or shininess, and they turn metal under them into paint. They cover every lit surface in the box, including whatever stands in it, fading where a surface turns away from the box's Z axis (walls, the sides of a unit) and near the box's top and bottom, so keep boxes thin. Unlit surfaces, sprites and the sky take no decals. Each part of the screen shows up to 32 decals and a frame up to 1,024, the nearest first; past that, the topmost in sort order are left out there.
  - A decal with a value outside its range, or a box scaled to zero along an axis, is left out with one log line; one whose picture is still loading appears once it has loaded. `scripts/MakeDecalTexture.py` writes the sample selection circle Overlook and Hall use.
- **Screen mask (fog of war):** a game calls `GameServices::SetScreenMask` with a grid of values over a rectangle of the ground: 255 shows a place as it is, 0 hides it, values between blend (explored ground no unit sees now, for example). Hidden places are darkened to `HiddenBrightness` and grayed to `HiddenSaturation`. Lit and unlit meshes are masked by their position on the ground, after fog; the sky, sprites and the UI are not. Places outside the rectangle take the value at its nearest edge. The mask lasts until `ClearScreenMask` or a scene change. The Samples game's `FogOfWar` system is the example: Overlook's near base and selected units see their ground, and the rest of the field is explored ground.

## The camera's look (2026-11-30)

Since M8's V5 ([VisualQualityDesign.md](VisualQualityDesign.md#v5--exposure-tone-mapping-and-color-2026-11-30)), the camera turns light into display colors like a real one. `CameraComponent` settings:

- **Exposure:** `ExposureMode` Manual uses `ExposureEv100`. Automatic adapts to the scene like an eye, within `AutoExposureMinEv100` to `AutoExposureMaxEv100`, taking about `AdaptationSeconds` to get most of the way; `ExposureCompensation` brightens (positive) or darkens it, in EV.
- **Tone curve:** `ToneMapper` AgX (default) rolls bright colors off softly toward white and keeps their hue; Neutral keeps colors below the highlights exactly as authored; ACES has the film look, with more contrast and saturation.
- **Color:** `Contrast` and `Saturation` (1 leaves the image as lit); `WhiteBalance` in kelvin, the light color that appears white, as on a camera (lower cools the image, higher warms it).
- **Bloom:** `BloomStrength`, 0 to 1 (default 0.04; 0 turns it off), is the share of light the lens spreads into a soft glow around bright lights and highlights.
- **Grading:** `GradingTable` names a texture of N slices of N x N (N^2 wide, N high) holding what each display color becomes; give its sidecar `color-space linear`. `scripts/MakeGradingTable.py` writes an identity table to edit in an image editor's color tools, or the sample warm evening grade Overlook uses.
