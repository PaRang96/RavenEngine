# SMAA

Unmodified files from [SMAA](https://github.com/iryoku/smaa), the reference implementation of Subpixel Morphological Antialiasing by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez, at commit `71c806a838bdd7d517df19192a20f0c61b3ca29d` (2013-11-06; the repository has no releases). Downloaded on 2026-11-30 from `https://raw.githubusercontent.com/iryoku/smaa/<commit>/<file>` (owner approval, docs/VisualQualityDesign.md, V-C and T18); every file matched the blob ID GitHub records for it.

| File | Bytes | SHA-256 |
| --- | --- | --- |
| `SMAA.hlsl` | 55,806 | `4db53d92ef0b45661f8450303589ffabce93c352cae4282a6f32dd2b80efbeb9` |
| `Textures/AreaTex.h` | 1,166,747 | `1933bf43ce86ba71f7ed5f0fa94b148610c634dc3395b9bc67a817d51ee73af2` |
| `Textures/SearchTex.h` | 8,610 | `1fac315ab5f87b60083c9b8387af17f056204d3d1bf21500f2acc5b3e8c1a37a` |
| `LICENSE.txt` | 1,470 | `2b848b67ba50ac40b53e11cf1ccdaee2a190ca83b4652cba695a5f1ce81f52ae` |

The [LICENSE](LICENSE.txt) is MIT. CMake stages it as `Licenses/smaa-LICENSE.txt` beside the application. The files keep their upstream CRLF line endings, like every vendored copy (`ThirdParty/** -text`).

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives outside it:

- **Shaders:** `Renderer/Shaders/Smaa.hlsli` selects `SMAA_CUSTOM_SL` and the high preset and defines the porting macros over Raven's bindless textures, then includes `SMAA.hlsl` by its path from the engine's shader folder. The three passes are `SmaaEdges`, `SmaaWeights` and `SmaaBlend` (`.frag.hlsl`).
- **Textures:** `Renderer/Vulkan/VulkanSmaaTextures.cpp`, the only file that includes `AreaTex.h` and `SearchTex.h` (through the `RavenSmaa` interface target), uploads them once as engine textures.

## Updating

1. Download `SMAA.hlsl`, `LICENSE.txt`, `Textures/AreaTex.h` and `Textures/SearchTex.h` at a commit of `iryoku/smaa` into an empty folder, keeping the `Textures` folder.
2. Run `cmake -DSOURCE=<that folder> -DCOMMIT=<commit> -P scripts/UpdateSmaa.cmake`.
3. Set `RAVEN_SMAA_COMMIT` in `cmake/RavenSmaa.cmake` and record the commit and hashes above.
