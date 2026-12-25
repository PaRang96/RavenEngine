# meshoptimizer

Unmodified files from [meshoptimizer](https://github.com/zeux/meshoptimizer) **1.3**. Downloaded on 2026-12-25 from the release's `meshoptimizer-1.3.tar.gz` (429,340 bytes, SHA-256 `d50a0b5e1323ba4379cdb32f89436c20652b7393445f8e18c88ae64445b67b77`, which matches the digest GitHub publishes for it; owner approval, docs/CrowdsDesign.md, CR2). Kept from the archive: `src/` whole and the license; its demo, tools, JavaScript and gltfpack parts are left out.

The [LICENSE.md](LICENSE.md) is MIT. CMake stages it as `Licenses/meshoptimizer-LICENSE.txt` beside the application.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenMeshoptimizer.cmake`](../../cmake/RavenMeshoptimizer.cmake):

- **Library:** a static `RavenMeshoptimizer`, built from the three files Raven calls (`allocator`, `simplifier`, `vcacheoptimizer`), optimized in Debug builds too, and linked privately into RavenCore. Game DLLs and public headers never see it.
- **Use:** [`Private/Assets/MeshLevels.cpp`](../../RavenEngine/Private/Assets/MeshLevels.cpp), the only file that includes it, makes the simpler levels of every imported mesh.

## Updating to a new release

1. Download the release's `meshoptimizer-<version>.tar.gz` and extract it into an empty folder.
2. Run `cmake -DSOURCE=<extracted meshoptimizer-<version> folder> -P scripts/UpdateMeshoptimizer.cmake`.
3. Set `RAVEN_MESHOPTIMIZER_VERSION` in `cmake/RavenMeshoptimizer.cmake` and record the release and hash above.
4. Build, run `MeshLevelTests`, and compare the characters' levels at their switch distances (docs/CrowdsDesign.md, CR2). A new simplifier may make other levels from the same model.
