# cgltf

Unmodified files from [cgltf](https://github.com/jkuhlmann/cgltf) **v1.15**, released 2025-02-09. Downloaded on 2026-11-30 from `https://raw.githubusercontent.com/jkuhlmann/cgltf/v1.15/<file>` (owner approval, docs/VisualQualityDesign.md, V-E).

| File | Bytes | SHA-256 |
| --- | --- | --- |
| `cgltf.h` | 202,865 | `e378a21c084bf1f288bb799de827bb26906efb024255f1ecf1705ea13f11c6ec` |
| `LICENSE` | 1,066 | `f619925f80ef862497aaf8e8155ef218fa6a2190055129523ca3df9119a9ba95` |

The [LICENSE](LICENSE) is MIT. CMake stages it as `Licenses/cgltf-LICENSE.txt` beside the application.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenCgltf.cmake`](../../cmake/RavenCgltf.cmake) and in the implementation block of [`Private/Assets/GltfModel.cpp`](../../RavenEngine/Private/Assets/GltfModel.cpp), the only file that includes it:

- **Library:** the header-only `RavenCgltf` interface target, a system include of RavenCore. Game DLLs and public headers never see it.
- **Files:** Raven reads the files itself and hands cgltf their bytes; buffers and images are resolved by Raven's own loader.

Untrusted files: cgltf validates indices and sizes when asked (`cgltf_validate`), which Raven always calls. Fuzz it before games load models from mods or downloads.

## Updating to a new release

1. Download `cgltf.h` and `LICENSE` from a release tag of `jkuhlmann/cgltf` into an empty folder.
2. Run `cmake -DSOURCE=<that folder> -P scripts/UpdateCgltf.cmake`.
3. Set `RAVEN_CGLTF_VERSION` in `cmake/RavenCgltf.cmake` and record the release and hashes above.
4. Build, then import the glTF test models (`scripts/FetchTestModels.py`).
