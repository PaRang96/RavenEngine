# Lighting guide

For designers lighting a Raven scene. Every value is in a real-world unit, so numbers from photography, lighting catalogues and light meters work as they are. The section on [starting values](#starting-values) gives tested starting points for common scenes; [ranges](#every-value-and-its-range) lists every value the engine accepts and what happens to one it does not.

The engine-side record of how each feature works is in [VisualQualityDesign.md](VisualQualityDesign.md); [MeshMaterials.md](MeshMaterials.md) describes each component in more detail. Look-development tools (live editing with a viewer) wait for the editor; until then values are set in the scene generators or through `RavenSceneTool dump`/`apply`, and scene files reload while the engine runs.

## The four units

| Quantity | Unit | Where | Think of it as |
| --- | --- | --- | --- |
| Illuminance | lux (lx) | the sun (`LightingComponent::SunIlluminance`) | how much light falls on a surface |
| Luminance | candela per square metre (cd/m²) | the sky, glowing materials and decals | how bright a surface looks |
| Luminous flux | lumen (lm) | local lights (`LocalLightComponent::Lumens`) | a bulb's total output, as printed on its box |
| Color temperature | kelvin (K) | every light, and the camera's white balance | low is warm and orange, high is cool and blue |

The camera turns light into a picture with its **exposure**, in EV100 (`CameraComponent::ExposureEv100`), as a real camera at ISO 100 does. A higher EV makes the picture darker: about 15 in sunlight, 0 at night. One EV is a factor of two.

### Matching exposure to light

- **From the light falling on the scene** (what a handheld light meter reads): EV100 = log2(lux / 2.5). Clear noon, 100,000 lux, gives 15.3; an office, 320 lux, gives 7; full moonlight, 0.3 lux, gives −3.
- **Night is exposed darker than the meter says,** so it reads as night: under a full moon (0.3 lux, −3 by the meter) start at about EV 0, three EV darker. Hall's camera adapts automatically between its torch-lit hall and the moonlit courtyard.
- **Automatic exposure** (`ExposureMode` Automatic) does this metering every frame, like an eye. Narrow `AutoExposureMinEv100` and `AutoExposureMaxEv100` to the scene's real range (for example 0 to 6 for a torch-lit interior, where a 400 lm torch puts about 3.5 lux on a wall 3 m away), so a dark corner does not turn day-bright and the sky does not turn black. `ExposureCompensation` then brightens (positive) or darkens the result by whole or partial EV.

### How bright a glowing surface looks

A glowing material or decal is seen through the camera's exposure, so the same luminance glows at night and vanishes in sunlight. A surface of 0.22 × 2^EV cd/m² shows as middle grey; about ten times that clearly glows.

| Exposure (EV100) | Typical scene | Middle grey | Clearly glowing |
| --- | --- | --- | --- |
| 15 | clear day | 7,000 cd/m² | 70,000 cd/m² |
| 13 | golden hour (Overlook) | 1,800 | 18,000 |
| 12 | overcast | 900 | 9,000 |
| 7 | brightly lit interior | 28 | 280 |
| 3 | torch-lit interior (Hall) | 1.7 | 17 |
| 0 | moonlit night | 0.2 | 2 |

Real references: a phone screen is about 500 cd/m², a lit sign 1,000 to 5,000, a fluorescent tube 10,000, the moon's disc 2,500, a candle flame about 10,000. Overlook's selection circles are 3,000 cd/m² (visible in its golden-hour light); Hall's ward circle is 2.5 cd/m² (a faint glow at night). Imported glTF models map an emissive strength of 1 to 1,000 cd/m², a bright lamp surface or screen; for another value give that part a material of your own (`MaterialComponent`), since the generated material files are written again whenever the model is imported.

## Starting values

Tested in the sample scenes where named. Values are "about": adjust by eye from there.

| Scene | Sun (lux, K) | Sky (cd/m², K) | Camera | Fog |
| --- | --- | --- | --- | --- |
| Clear noon (Sponza) | 100,000, 5,600–5,800 | 8,000, 9,000 | EV 15, or automatic (Sponza) | none, or haze at 20,000 m visibility |
| Morning or afternoon | 30,000–60,000, 4,500–5,500 | 5,000, 9,000 | EV 14 | haze 10,000–20,000 m |
| Golden hour (Overlook) | 15,000, 3,600 | 2,500, 9,000 | EV 13 | haze 2,500 m, halving height 25 m, sun scattering 0.7 |
| Sunset, sun on the horizon | 1,000, 2,500–3,000 | 300–500, 8,000 | EV 9–10 | haze 5,000 m |
| Overcast | 2,000–10,000, 6,500 | 2,000, 7,000 | EV 12 | mist 1,000–3,000 m |
| Full-moon night (Hall's courtyard) | 0.3, 4,100 | 0.03–0.05, 12,000 | EV 0 manual, or automatic | optional low mist |
| Torch-lit interior at night (Hall) | moonlight outside | as above | automatic | none indoors |
| Office or shop interior | daylight outside | as above | EV 7 | none indoors |

For local lights:

| Light | Lumens | Kelvin | Range |
| --- | --- | --- | --- |
| Candle | 12 | 1,850 | 2–3 m |
| Hand torch (fire) | 100–400 | 1,900 | 5–8 m |
| Campfire or brazier | 1,000–2,500 | 1,900–2,000 | 10–15 m |
| Household bulb | 800 | 2,700 | 8–10 m |
| Bright bulb (100 W equivalent) | 1,600 | 2,700–3,000 | 10–12 m |
| Car headlight (spot) | 1,500 | 4,500–6,000 | 30–50 m |
| Street lamp | 5,000–20,000 | 2,000 (sodium) or 4,000 (LED) | 20–30 m |
| Window panel at night, lit from inside (rect) | 2,000 | 2,700 | 6–10 m |
| Floodlight | 20,000–100,000 | 4,000–5,700 | 50–100 m |

A point light of L lumens lights a surface d metres away facing it with L / (4π d²) lux: an 800 lm bulb gives 16 lux at 2 m (EV about 3 by the meter rule above), which is why a room lit by one bulb looks dim next to an office. A spot's cone does not concentrate its light: a spot is as bright as a point light of the same lumens, only cut to its cone. A rect panel gives its lumens from its front face, so its surface looks L / (π × area) cd/m² bright.

Color temperatures: candle 1,850 K, fire 1,900, sodium street lamp 2,000, warm bulb 2,700, halogen 3,200, neutral LED 4,000, moonlight 4,100, noon sun 5,800, daylight 6,500, overcast sky 7,000, blue sky 9,000 to 12,000. The camera's `WhiteBalance` names the temperature that appears white: set it to the main light's to neutralize its tint (2,700 under bulbs makes them look white), or leave 6,500 to keep warm light warm.

## Bounce light (global illumination)

At medium and high quality, light bounces: sunlit ground lights the undersides of what stands on it, a coloured wall tints the floor beside it, and a room the sky cannot reach is dark unless something inside it is lit. The sun, the sky, local lights and glowing materials all bounce. Nothing is baked or placed by hand; the engine works it out while the game runs, so moved objects, switched lights and a turning sun are followed as they happen. The engine's record is [GlobalIlluminationDesign.md](GlobalIlluminationDesign.md).

**How it works, in short.** The engine keeps a coarse copy of the scene in cubes (voxels): 0.25 m near the camera, then 0.5, 1 and 2 m farther out. Grids of light probes around the camera trace rays through that copy and remember the light arriving from each direction and how far away the nearest surface is; each surface takes its bounce light from the probes around it that can see it. At high, a finer layer sits on top: probes on the visible surfaces themselves, one in every 32 × 32 pixels of the screen, trace their own rays, first across what the screen shows, then through the copy. They catch what the grids are too coarse for: the dark gap between two soldiers, a unit's shade on the ground beside it, the foot of a wall. Units count here even though they stay out of the cubes, so a crowd darkens the ground between its ranks. Glossy reflections are traced through the same copy.

**What it means when lighting a scene:**

- **Interiors are dark unless lit.** Without bounce light, the sky lights every surface a little, indoors too. With it, a room with no windows is lit only by what is inside it, as a real one is. Light interiors with local lights and glowing materials, and expose for them (EV 7 for a brightly lit interior, about 3 for torchlight), rather than raising the exposure until the room turns grey.
- **Walls 0.25 m thick keep light on their side,** for the sun, the sky and local lights: the GI test room (below) is the reference. One known limit: where a thin floor has open sky or a lit room right beneath it, as an upper storey has, a thin bright line can show where its walls meet the floor.
- **Small things bounce little.** An object much smaller than the cubes around it (a cup, a thin pole) barely shows in the copy. It is lit and shadowed as usual; it only adds little bounce of its own.
- **Glowing materials light their surroundings,** in proportion to their glowing area: a surface of L cd/m² gives off π × L lumens per square metre, so a 1 m² panel at 150 cd/m² lights a room about as a 470 lm bulb would. A glowing surface smaller than a cube is averaged into it, so tiny bright dots light less than their brightness suggests.
- **Changes follow within a second.** A light switched or moved, the sun turned or a material edited shows in the bounce light within about 8 frames and reaches its final look within about 40, two thirds of a second at 60 FPS. After a fast camera move, soft patches the size of a probe cell can show for a moment as new probes fill in.
- **Reflections are glossy, not mirror-sharp.** A polished floor reflects the lit room around it, softened to the copy's cubes.

**Known limits** (accepted for now, 2027-01-02; the record is in [GlobalIlluminationDesign.md](GlobalIlluminationDesign.md#gis-joint-review-2027-01-01)):

- **Normal maps do not reach bounce light or reflections.** A bumpy surface takes its bounce as if it were flat; its direct light still shows the bumps.
- **Units far from the camera have soft edges in their bounce light,** which is read at half the screen's size.
- **Some reflections stay grainy,** and mirror-like reflections of lamps are dimmed, so that a single bright pixel cannot flicker.
- **Far ground under dense rows of small objects reads darker than it should,** most likely because the far cubes see the rows as nearly solid.
- **Not yet tested: a glowing surface on a thin wall that two rooms share** may light the room behind the wall, since a cube keeps one light for both its sides. If a room brightens beside such a wall, this is the likely cause.
- **The F7 *indirect light* view is not the final image.** At high it shows less of local lights' bounce, because the screen's probes there cannot see the lit scene; at medium and high its reflections can show a little light in a closed room that the shaded view does not. Judge the bounce in the shaded view.

**Quality tiers.** High keeps three probe grids, with probes 1, 4 and 16 m apart, adds the screen's probes, and traces reflections at half the screen's size. Medium keeps the two nearer grids without the screen's probes, so contact shade between close objects is softer, updates half as many probes each frame, so light settles more slowly after a change, and traces reflections at a quarter of the size. Low has no bounce light: the sky lights every surface evenly. Light a scene at high and check it at medium and low.

**Checking it.** F7 cycles the debug views: *voxels* shows the copy, *probes* the probes as spheres lit by what they see, *reflections* the traced reflections alone, *indirect light* only the sky's and the bounce light, *without GI* the scene lit by the sky as at low, *probe age* how recently each probe was updated, and *probe states* where each probe stands: grey on its grid point, blue moved away from a surface, red switched off because it sits on or inside one. In the Samples' free flight, L switches every local light off and on, J moves every local light 1 m (Shift+J moves them back) and K turns the sun 30 degrees, to watch the bounce follow. `--gi off` on the command line runs without bounce light, and `--screen-probes off` without the screen's probes, to compare.

**The GI test room** (`Levels/TestRoom.ravenscene`) holds two closed rooms with 0.25 m walls, floor and roof under the midday sun, exposed at EV 7. The camera's room is lit only by a glowing green panel (`Materials/Glow.ravenmaterial`); the other room by a deep orange lamp half a metre from the shared wall. Set the panel's `emissive-luminance` to 0 while the engine runs and the camera's room turns black: any light left there came through a wall.

## Every value and its range

A value outside its range is never clamped or changed: the part it belongs to falls back, with one warning in the log (repeated only when the problem changes), and the rest of the scene is drawn as authored (FD-06). Which part falls back is listed per component.

### Sun and sky (`LightingComponent`)

The first one in the scene lights it. Out of range: the sun and sky together fall back to the default clear noon (the values below), and a sky photograph is not used.

| Value | Unit | Range | Default |
| --- | --- | --- | --- |
| `Direction` | the way sunlight travels, world space | any finite vector except zero | straight down (0, 0, −1) |
| `SunIlluminance` | lux | 0 to 10,000,000 (0 is no sun, and no sun shadows) | 100,000 |
| `SunTemperature` | K | 1,000 to 40,000 | 5,800 |
| `SkyLuminance` | cd/m², the sky's mean | 0 to 10,000,000 | 8,000 |
| `SkyTemperature` | K | 1,000 to 40,000 | 9,500 |
| `Sky` | a sky photograph asset | a Radiance `.hdr`, equirectangular (twice as wide as tall), 16 to 8,192 pixels wide, a file of at most 256 MiB | none: the sky is computed from the sun |

- Without a photograph the sky is a clear atmosphere computed for the sun, so it follows the sun's height, brightness and color; `SkyLuminance` and `SkyTemperature` are not used then.
- A photograph is scaled so its mean luminance is `SkyLuminance` and turned so its sun lies where `Direction` comes from: set the sun's height to match the photograph's. While it loads, the sky is not drawn and `SkyLuminance` and `SkyTemperature` light every surface evenly.
- **Photograph size** (owner, 2026-12-06): up to 8,192 pixels wide, where one photo pixel meets about one screen pixel at 2560 × 1440 with a 60-degree view, so 8K photographs (most sky libraries' largest) look sharp; 4K ones look a little soft at that resolution. A photograph that size takes 256 MiB of video memory and, while it loads, 0.8 to 1 GB of memory. A photograph the engine cannot read (wrong format, shape or size) stops its scene from loading, with a message naming the file and the reason.
- The sun casts shadows up to 150 m from the camera at high quality and 100 m at medium and low.

### Camera (`CameraComponent`)

Out of range: the exposure falls back to EV 15 and the look (tone curve, color, bloom) to its defaults; the sun, sky and lights are kept.

| Value | Unit | Range | Default |
| --- | --- | --- | --- |
| `ExposureEv100` | EV100 | −16 to 32 | 15 |
| `ExposureMode` | Manual or Automatic | | Manual |
| `ExposureCompensation` | EV, added to automatic exposure | −16 to 16 | 0 |
| `AutoExposureMinEv100`, `AutoExposureMaxEv100` | EV100 | −16 to 32, minimum not above maximum | −4, 18 |
| `AdaptationSeconds` | seconds to adapt most of the way | 0 to 60 | 1 |
| `ToneMapper` | AgX, Neutral or ACES | | AgX |
| `Contrast` | 1 leaves the image as lit | 0.1 to 4 | 1 |
| `Saturation` | 0 grey, 1 as lit | 0 to 4 | 1 |
| `WhiteBalance` | K that appears white | 1,000 to 40,000 | 6,500 |
| `BloomStrength` | share of light spread into a glow | 0 (off) to 1 | 0.04 (a clean modern lens; 0.1 and more looks hazy) |
| `GradingTable` | a linear texture of N slices of N × N | | none |

### Local lights (`LocalLightComponent`)

Out of range: that light is left out until the value is fixed; other lights are kept.

| Value | Unit | Range | Default |
| --- | --- | --- | --- |
| `Shape` | Point, Sphere, Spot or Rect | | Point |
| `Lumens` | lm | 0 to 1,000,000,000 | 800 |
| `Temperature` | K | 1,000 to 40,000 | 2,700 |
| `Range` | m; the light fades smoothly to nothing there | 0.01 to 100,000 | 10 |
| `Radius` (Sphere) | m | 0 to 100 | 0.05 |
| `InnerAngleRadians` (Spot) | half-angle of the full-brightness core | 0 to 1.57 (a larger inner angle than outer is treated as equal) | 0.35 (20°) |
| `OuterAngleRadians` (Spot) | half-angle where the light ends | 0.001 to 1.57 (90°, a hemisphere) | 0.6 (34°) |
| `Width`, `Height` (Rect) | m | 0.001 to 1,000 | 1, 1 |
| `CastShadows` | | | off |

- **How many draw:** the 1,024 nearest lights in view each frame, and up to 64 in any part of the screen. Keep `Range` as short as looks right: it is the light's cost.
- **Shadows:** of the lights allowed to cast, the nearest in view draw shadows: 8 at high quality, 4 at medium, 2 at low, with soft edges at high and medium and hard ones at low. A point or sphere light's shadow draws the meshes in its range six times, a spot or rect once. Set a flame or bulb mesh beside its own light to `Shadows` Off on its `StaticMeshComponent`.

### Height fog (`FogComponent`)

The first one in the scene applies. Out of range: the scene has no fog until the value is fixed.

| Value | Unit | Range | Default |
| --- | --- | --- | --- |
| `VisibilityMeters` | m one sees at the base height (to 2% contrast) | 1 to 1,000,000 | 2,000 |
| `BaseHeight` | m | any finite height | 0 |
| `HalvingHeight` | m of height over which the fog thins by half | 0.1 to 100,000 | 50 |
| `Albedo` | share of light scattered, per channel, linear | 0 to 1 each | 0.9, 0.9, 0.9 |
| `SunScattering` | how much the fog brightens toward the sun | 0 (even) to 0.95 (a bright halo) | 0.6 |

Typical visibility: thick fog 50 m, mist 1,000 m, haze 20,000 m. The sun lights fog without shadows, so give interiors no fog or a low one.

### Decals (`DecalComponent`)

Out of range, or a box scaled to zero along an axis: that decal is left out until it is fixed.

| Value | Unit | Range | Default |
| --- | --- | --- | --- |
| `Color` | linear RGB tint and opacity | 0 to 1 each | 1, 1, 1, 1 |
| `EmissiveLuminance` | cd/m² at full color | 0 to 1,000,000,000 | 0 |
| `SortOrder` | higher draws over lower | any whole number | 0 |

The 1,024 nearest decals in view draw each frame, up to 32 in any part of the screen.

### Materials (`.ravenmaterial`)

A value out of range rejects the material file with a message naming the setting; when the file is edited while the engine runs, the last version that loaded stays on screen.

| Setting | Meaning | Range | Default |
| --- | --- | --- | --- |
| `base-color r g b a` | linear color and opacity | 0 to 64 each (1 is full; colors above 1 are not physical) | 1 1 1 1 |
| `metallic` | 0 paint, plastic, stone; 1 bare metal | 0 to 1 | 0 |
| `roughness` | 0 mirror, 1 chalk | 0 to 1 | 0.5 |
| `normal-scale` | strength of the normal map | 0 to 16 | 1 |
| `occlusion-strength` | strength of the occlusion map | 0 to 1 | 1 |
| `emissive r g b` | linear color of the emitted light | 0 to 64 each | 1 1 1 |
| `emissive-luminance` | cd/m², how bright it glows | 0 to 1,000,000,000 | 0 (no glow) |
| `alpha-cutoff` | above 0, texels with less alpha are cut out | 0 to 1 | 0 (opaque) |

Real surfaces are seldom pure: keep base colors between about 0.02 (charcoal) and 0.9 (fresh snow), and real metals' colors bright (0.5 to 1). F7's roughness and metallic views show the values after maps and decals.

### Player settings

`GraphicsSettings` (`GameServices::SetGraphicsSettings`) holds the quality tier (low, medium, high), the anti-aliasing (TAA, SMAA, none), TAA's sharpening (0 to 1, default 0.5) and the render scale (0 automatic, the default; 0.5 to 1 fixed, the share of the output's pixels rendered along each axis). All four are saved in the player's profile. A game picks its own starting values, except the render scale, with a `graphics-defaults` line in its project file ([SceneWorkflow.md](SceneWorkflow.md#project-data-and-asset-identity)); the player's saved choice replaces them. They are the player's, not the scene's: light a scene at high quality and check it at low, where sun shadows are coarser, fewer local lights cast shadows and ambient occlusion is at quarter size.
