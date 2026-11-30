# MikkTSpace

Unmodified files from [MikkTSpace](https://github.com/mmikk/MikkTSpace) at commit [`3e895b49d05ea07e4c2133156cfa94369e19e409`](https://github.com/mmikk/MikkTSpace/commit/3e895b49d05ea07e4c2133156cfa94369e19e409) (2020-03-25), the repository head; MikkTSpace has no releases. Downloaded on 2026-11-30 from `https://raw.githubusercontent.com/mmikk/MikkTSpace/3e895b49d05ea07e4c2133156cfa94369e19e409/<file>` (owner approval, docs/VisualQualityDesign.md, T7).

| File | Bytes | SHA-256 |
| --- | --- | --- |
| `mikktspace.c` | 57,439 | `de87e74107df766ce68108801262bd8d53899414236b59810509a8fc2a51e288` |
| `mikktspace.h` | 8,209 | `17fc433894f24c73753d548086cc4d8c5c0379f4a6edfb98b5da243e4f0bc3d0` |

The license is the zlib license in the header of both files. It asks for no notice in binary distributions; CMake still stages `mikktspace.h` as `Licenses/MikkTSpace-mikktspace.h.txt`, so players have it with the other licenses.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenMikkTSpace.cmake`](../../cmake/RavenMikkTSpace.cmake):

- **Library:** a static `RavenMikkTSpace`, built from `mikktspace.c` as C and linked privately into RavenCore. Game DLLs and public headers never see it.
- **Use:** [`Private/Assets/MeshTangents.cpp`](../../RavenEngine/Private/Assets/MeshTangents.cpp) generates tangents for meshes that arrive without them, so normal maps baked in Blender, Substance and most tools shade as their authors saw them.

## Updating to a new commit

1. Download `mikktspace.c` and `mikktspace.h` from a commit of `mmikk/MikkTSpace` into an empty folder.
2. Run `cmake -DSOURCE=<that folder> -P scripts/UpdateMikkTSpace.cmake`.
3. Record the commit and hashes above and in `cmake/RavenMikkTSpace.cmake`.
4. Build, then compare a normal-mapped glTF test model with its reference render.
