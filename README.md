# RavenEngine

RavenEngine is a C++23 game engine on Vulkan, built for fast iteration: game code, shaders and content reload while the game runs and keep the world's state. Its parts are a data-oriented ECS, a GPU-driven renderer that draws 50,000 moving objects at 165 frames a second on the minimum-spec laptop, Jolt physics, an engine-owned UI and text stack for every script, an audio mixer, players packaged with crash reports, and the foundations of an editor. 3D is the target.

**Start here:** [docs/GettingStarted.md](docs/GettingStarted.md) goes from a fresh clone to a running, changed and packaged game.

## State

Windows x64 is the head platform and runs everything below. macOS on Apple silicon follows it through the platform interfaces and runs the same games, reload paths, crash reports and players ([MacOSBuild.md](docs/MacOSBuild.md), 2026-12-06). Linux does not run games yet ([PlatformHandoff.md](docs/PlatformHandoff.md)). Milestones, exit criteria and decisions are in [ROADMAP.md](ROADMAP.md); active tasks in [TODO.md](TODO.md); past evidence in [MilestoneHistory.md](docs/MilestoneHistory.md).

The current milestone is M9, the editor's foundations ([EditorDesign.md](docs/EditorDesign.md)). Built on Windows so far: edit and play worlds with Play and Stop, undo and redo for every change, typed text with IME and the clipboard, and the UI widgets with display hints for component fields. The engine reads and writes JSON (on yyjson), CSV and layered INI settings files ([DataFormats.md](docs/DataFormats.md)), and games show text through string tables: JSON per language with ICU messages, numbers in each language's style ([UIDesign.md](docs/UIDesign.md#string-tables-m9-f4-2026-12-09)). Commands with rebindable keys, the editor viewport and selection, move/rotate/scale handles and saving with recovery copies come next. The editor's panels are M10.

Tested with Visual Studio 2026 (MSVC 14.51) on the test laptop and Visual Studio 2022 on CI, CMake 3.28 to 4.3.1, Ninja, Vulkan SDK 1.4.309 and 1.4.357, and Python 3.10. The test laptop (i7-12700H, RTX 3070 Ti Laptop GPU) is the minimum spec: every performance target is met there.

macOS is tested on an Apple M1 Pro (macOS 26.5.1) and an Apple M4 Pro (macOS 27.0) with Apple clang 21, CMake and Ninja from Homebrew, Vulkan SDK 1.4.363 (MoltenVK and KosmicKrisp) and Python 3.15 (3.14 on the M4 Pro). Its frame times are recorded, not held to the laptop's budgets ([M1 Pro](docs/MacOSBuild.md#frame-times-2026-12-07), [M4 Pro](docs/MacOSBuild.md#apple-m4-pro-2026-12-25)).

## Build and run

From a Visual Studio x64 developer prompt:

```powershell
cmake --preset x64-debug
cmake --build out/build/x64-debug
ctest --preset x64-debug
.\out\build\x64-debug\RavenEngine\RavenEngine.exe --game Arena
```

`RavenEngine.exe` runs one game root, Samples by default, with live reload; `--no-watch` runs built content, and `--edit` opens the start scene for editing (F8 plays, Ctrl+F8 stops and returns to the edited world). `x64-release` builds optimized. `x64-asan` (AddressSanitizer on the CPU tests) and `x64-analyze` (MSVC code analysis) are checking builds ([ReleaseDesign.md](docs/ReleaseDesign.md), R4). CI builds Debug, Release and the sanitizer build and runs the CPU tests on every push ([workflow](.github/workflows/windows.yml)); a macOS job builds Debug and Release and runs the same tests ([workflow](.github/workflows/macos.yml)), and a Linux job compiles the shared code.

Package a game for players with `python scripts/BuildPlayer.py --preset x64-release --profile arena` ([PlayerBuild.md](docs/PlayerBuild.md)). On macOS, build with the `macos-debug` and `macos-release` presets after `source scripts/macos-env.sh`, and package with `--preset macos-release` ([MacOSBuild.md](docs/MacOSBuild.md)).

## Layout

```text
RavenEngine/
  Public/Raven/     The engine's public headers: everything a game may include
  Private/          Implementation: Core (application, frame pipeline, reload, jobs, logging), ECS,
                    Scene, Assets, Renderer (Vulkan), Physics (Jolt), Audio, Text, UI, Editor,
                    Tools, Host
  Private/Platform/ Native backends per OS (Windows, Mac, Linux, Posix, Fallback)
Games/<Name>/       A game root: Source (its module), Content (scenes and assets), Tools, CMakeLists.txt
  Samples/          3D sample scenes and stress scenes
  Arena/            The sample game, which is also the determinism and measurement harness
ThirdParty/         Vendored libraries, byte-identical upstream copies, never edited
cmake/              Build settings, source discovery, game builds, one settings file per library
Tests/              Tracked tests (CTest) and benchmarks
BuildProfiles/      Player package profiles
docs/               Design notes and subsystem documents
```

Source files enroll by folder; there are no per-file lists. Third-party code is never edited: each library's settings live in its `cmake/Raven<Lib>.cmake`, an update script replaces it, and CI checks every vendored file against its manifest.

## How it fits together

- **Host and games.** One generic host runs a game root. A game is a DLL that registers its systems and components; the host owns the world, so a rebuilt DLL swaps in and keeps every component value ([EngineModules.md](docs/EngineModules.md), [DataModelDesign.md](docs/DataModelDesign.md)).
- **The contract.** A game sees only `RavenEngine/Public`. A change there, or to the build files, changes the contract hash; the running host refuses such a module and asks for a rebuild and restart, so it never runs code built against other headers.
- **ECS.** Components are plain, trivially copyable values in sparse-set pools, declared with `RAVEN_COMPONENT` and its field list. Systems run per fixed step or per frame and borrow views only during one update. Structural changes go through Commands applied at phase ends ([ECSDesign.md](docs/ECSDesign.md)).
- **Content.** Every asset has a stable UUID: imported files (PNG, FBX, audio) in a `.ravenasset` sidecar, Raven's own formats (scenes, materials, sound events) in their header. Scenes are a generic, self-describing format that loads by field name across component changes; `RavenSceneTool dump` and `apply` turn them into text and back ([SceneWorkflow.md](docs/SceneWorkflow.md), [AssetSystem.md](docs/AssetSystem.md)).
- **Rendering.** Vulkan 1.2 with dynamic rendering. A host-owned render world, synced from change ticks, feeds GPU culling and indirect draws, with bindless materials and per-material shaders ([RendererDesign.md](docs/RendererDesign.md), [GpuDrivenDesign.md](docs/GpuDrivenDesign.md), [RenderingContentDesign.md](docs/RenderingContentDesign.md)). Scenes are lit in real-world units ([LightingGuide.md](docs/LightingGuide.md)).
- **Services.** Input mapping with rebinding, fixed-step simulation with determinism level 1, Jolt physics and character movers, the audio mixer, text and UI, user data and profiles, and a shared job system ([GameServicesDesign.md](docs/GameServicesDesign.md), [JobSystemDesign.md](docs/JobSystemDesign.md)).
- **Editor foundations.** The edited world and a play copy of it are separate registries, so Stop returns to the world exactly as it was. Every edit goes through one recorded history with undo and redo. UI widgets read a component's display hints (labels, real-world units, ranges) from its `RAVEN_COMPONENT_DISPLAY` table ([EditorDesign.md](docs/EditorDesign.md), [UIDesign.md](docs/UIDesign.md)).
- **Diagnostics.** Each run writes a log; a crash writes a minidump with the log to the user-data folder, and players are told where it is ([ReleaseDesign.md](docs/ReleaseDesign.md)).

## Contributing

Every change follows [docs/CodingRules.md](docs/CodingRules.md). Platform contributors start from the [port contract](docs/PlatformHandoff.md#port-contract-2026-11-27) and the [macOS build guide](docs/MacOSBuild.md). Keep tracked tests minimal: add one to guard behavior that an upcoming change rewrites.

## Licenses

Players ship every vendored library's license and the fonts' OFL files in `Licenses/`. The libraries and their versions are listed in each `ThirdParty/<Library>/README.md`.
