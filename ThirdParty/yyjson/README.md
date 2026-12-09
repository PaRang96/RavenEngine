# yyjson

Unmodified files from [yyjson](https://github.com/ibireme/yyjson) **0.13.0**, released 2026-09-08 (tag commit `6447536015f3d600f3d65323b10976103b337ca7`). Downloaded on 2026-12-09 from `https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/<file>`, keeping the release's `src/` layout (owner approval, docs/DataFormats.md, DF-2).

| File | Bytes | SHA-256 |
| --- | --- | --- |
| `src/yyjson.c` | 424,765 | `d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e` |
| `src/yyjson.h` | 330,896 | `ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca` |
| `LICENSE` | 1,084 | `45e384d3d52c73cba3a64d6e6c25d47cd738cd8a55c30629e3201046eda62947` |

The [LICENSE](LICENSE) is MIT. CMake stages it as `Licenses/yyjson-LICENSE.txt` beside the application.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenYyjson.cmake`](../../cmake/RavenYyjson.cmake):

- **Library:** a static `RavenYyjson`, built from `src/yyjson.c` as C and linked privately into RavenCore. Game DLLs and public headers never see it; games use Raven's own JSON classes (docs/DataFormats.md, section 5).
- **Compiled out:** yyjson's file functions (`YYJSON_DISABLE_FILE`). Raven reads and writes the files itself, so paths are UTF-8 on every OS and errors name the file.
- **Kept:** the reader and writer, the mutable document used for writing, UTF-8 validation, exact number conversion, and the non-standard flags (comments, trailing commas). Which of those flags Raven's reader turns on is DF-3.

Untrusted files: yyjson validates UTF-8 and bounds while reading and has been fuzzed upstream (OSS-Fuzz). Raven still caps nesting depth and file size in its own reader before games load JSON from mods or downloads.

## Updating to a new release

1. Download `src/yyjson.c`, `src/yyjson.h` and `LICENSE` from a release tag of `ibireme/yyjson` into an empty folder, keeping `src/`.
2. Run `cmake -DSOURCE=<that folder> -P scripts/UpdateYyjson.cmake`.
3. Set `RAVEN_YYJSON_VERSION` in `cmake/RavenYyjson.cmake` and record the release and hashes above.
4. Build and run the CPU tests.
