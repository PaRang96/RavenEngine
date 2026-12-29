# Getting started on Windows

This walks a new developer from a fresh clone to a running, changed and packaged game, in order. Each step says what you should see. Windows x64 is the head platform. macOS follows it with the same steps in its own shell commands ([MacOSBuild.md](MacOSBuild.md)); Linux does not run games yet ([PlatformHandoff.md](PlatformHandoff.md)).

## 1. Install the tools

| Tool | Tested with | Notes |
| --- | --- | --- |
| Visual Studio with **Desktop development with C++** | Visual Studio 2026 (18), MSVC 14.51, on the test laptop; Visual Studio 2022 on CI | MSVC with C++23 (Visual Studio 2022 17.13 or newer). The workload brings CMake and Ninja. |
| CMake | 4.3.1, bundled with Visual Studio; the floor is 3.28 | Put Visual Studio's CMake first on PATH if an older one is installed. |
| Vulkan SDK | 1.4.357.0 on the laptop, 1.4.309.0 on CI | Provides the headers, the loader's import library, DXC and the validation layers. |
| Python 3 | 3.10 | Runs the packaging, smoke and benchmark scripts. |
| Git | 2.45 | |
| A GPU with Vulkan 1.2 | NVIDIA RTX 3070 Ti Laptop GPU (the minimum spec), Intel Iris Xe | See [GPU requirements](PlatformHandoff.md#gpu-requirements). |

## 2. Clone and build

Open **x64 Native Tools Command Prompt for VS** (or **Developer PowerShell for VS**, x64), so `cl.exe` and `VSINSTALLDIR` are set. VS Code's CMake Tools sets them for you. Then:

```powershell
git clone https://github.com/PaRang96/RavenEngine.git
cd RavenEngine
cmake --preset x64-debug
cmake --build out/build/x64-debug
```

The first build compiles the engine, the vendored libraries and both games' modules: about two minutes on the test laptop. Use `x64-release` for an optimized build. Check it:

```powershell
ctest --preset x64-debug
```

All tests should pass. On a machine without a Vulkan GPU, add `-LE gpu` to skip the tests that need one.

## 3. Run the sample games

```powershell
.\out\build\x64-debug\RavenEngine\RavenEngine.exe
.\out\build\x64-debug\RavenEngine\RavenEngine.exe --game Arena
```

The first command opens **Samples**, a set of 3D scenes: WASD and Q/E move (Shift for eight times as fast), L switches the lights off and on and K turns the sun (to watch global illumination follow), right-drag looks (the middle button in the Battle scene, whose left button selects and right button gives orders), the wheel changes the field of view, left-click picks, F4 goes to the next scene and F3 restarts it. The second opens **Arena**: WASD or the arrows steer the craft, Space jumps, Q/E turn the camera and Esc pauses; collect the cyan cells and avoid the red drones.

Both are development launches: the engine watches the game's sources, content and shaders and reloads them while it runs. Other engine keys: F5 reloads the game module, F6 cycles UI previews, F7 the render view (shaded, unlit, normals, wireframe, shadow cascades, ambient occlusion, roughness, metallic, overdraw, the voxel copy global illumination traces through, its probes drawn as spheres with the light they hold, the glossy reflections it traces, the sky's and GI's light alone, the scene without GI, how long ago each probe was updated, [GlobalIlluminationDesign.md](GlobalIlluminationDesign.md#11-implementation-record), and the LOD each mesh is drawn with, [AssetSystem.md](AssetSystem.md#lods-and-merged-parts-2026-12-25)), Shift+F7 the graphics quality (low, medium, high; not saved), Ctrl+F7 shows the GPU time of each render pass, F8 pauses play (F9 steps, Shift+F8 restarts), F10 shows colliders, Shift+F10 the characters' joints, their bounds and what their animation graphs are doing ([AnimationGuide.md](AnimationGuide.md#look-inside)), Ctrl+F5 and Ctrl+F9 quick-save and quick-load. `--edit` opens the start scene for editing (the editor is being built in M9): F8 plays a copy of it, Ctrl+F8 stops and returns to the unchanged scene. While editing, the right mouse button looks around (with W, A, S, D, E and Q to fly, the wheel for the speed), Alt with the left button orbits, the middle button pans and the wheel zooms; a click selects (Ctrl+click, or Command+click on a Mac, adds), F frames the selection, H hides it and L locks it (Alt+H and Alt+L undo all), Alt+1 to Alt+4 switch between the perspective, top, front and side views, and G turns the grid off and on; Space plays the selected characters' clip and the comma and full stop keys change it, without changing the scene ([AnimationGuide.md](AnimationGuide.md#try-a-clip-in-the-editor)) ([EditorDesign.md](EditorDesign.md#f6--the-viewport-2026-12-11-built-on-macos)). Q, W, E and R pick the select, move, rotate and scale tools and X switches between world and local axes; dragging a handle snaps to the game's steps (hold Ctrl, or Command on a Mac, for free movement), Esc cancels a drag, and dragging a selected object's body slides it over the surface under the cursor ([F7](EditorDesign.md#f7--the-move-rotate-and-scale-handles-2026-12-11-built-on-macos)). Ctrl+S saves the scene (on a Mac, Command takes Ctrl's place in these keys); unsaved edits get a recovery copy about every minute and before Play, which the next start offers (Ctrl+Shift+R recovers it, Ctrl+Shift+D discards it), and a scene file changed on disk while there are unsaved edits waits for Ctrl+Shift+K (keep mine) or Ctrl+Shift+L (load the file) ([F8](EditorDesign.md#f8--saving-2026-12-11-built-on-macos)). `--ui-probe` shows a text-field test panel above the game (Korean through the IME, Arabic, clipboard; M9 F3). `--no-watch` runs the built content instead. `--language <tag>` shows the game's text in one language for the run, such as `ko` or `pt-BR` (string tables, [UIDesign.md](UIDesign.md#string-tables-m9-f4-2026-12-09)). `--quality low|medium|high`, `--anti-aliasing taa|smaa|none` and `--sharpening <0-1>` (after TAA, default 0.5) choose the graphics settings for one run, over the ones the game saved for the player and the game's own starting values (`graphics-defaults` in its project file, [SceneWorkflow.md](SceneWorkflow.md#project-data-and-asset-identity)). `--occlusion off` draws everything in the camera's view, hidden or not, for comparing frames and timings ([CrowdsDesign.md](CrowdsDesign.md#21-occlusion-culling-2026-12-29)). To light a scene, start from [LightingGuide.md](LightingGuide.md).

Each run writes a log to `out/User/<game>/Logs` and, if it crashes, a report to `out/User/<game>/Crashes` ([ReleaseDesign.md](ReleaseDesign.md), R1 and R2).

## 4. Change a game while it runs

With Samples running, open `Games/Samples/Source/FreeFly.cpp` and change `FreeFlySpeed` from `4.0f` to `12.0f`. Save. Within about two seconds the log says `Game module activated, generation 2`, and the camera moves three times faster; the scene, the camera position and every component value stay as they were.

What reloads while running:

- **Game code** (`Games/<game>/Source`): the module rebuilds in the background and swaps in. A compile error keeps the running code and logs the error.
- **Components:** add, remove or reorder fields of a game component; values carry over by field name ([DataModelDesign.md](DataModelDesign.md)).
- **Content:** scenes, the project file, PNG, FBX, materials, material shaders and sound events, with the last good version kept when an edit is broken ([SceneWorkflow.md](SceneWorkflow.md), [AssetSystem.md](AssetSystem.md)).
- **Engine shaders.**

What needs a host rebuild and restart: any change under `RavenEngine/` (engine code or public headers) or `cmake/`. The running engine reports it instead of reloading. Build only the game while the engine runs with `cmake -P out/build/x64-debug/RavenEngine/GameBuild/<game>/BuildGame.cmake`; a full engine build would try to overwrite files the engine has loaded.

To debug game code, attach Visual Studio to `RavenEngine.exe` and set breakpoints in the game's sources; see [Edit and Continue against runtime reload](EngineModules.md).

## 5. Start your own game

A game is a folder under `Games/` with its code, content and a three-line `CMakeLists.txt`. The quickest start is a copy of Arena:

1. Copy `Games/Arena` to `Games/MyGame`.
2. In `Games/MyGame/CMakeLists.txt`, change `project(ArenaGame ...)` to `project(MyGameGame ...)` and `raven_add_game(Arena)` to `raven_add_game(MyGame)`.
3. Reconfigure and build: `cmake --preset x64-debug`, then `cmake --build out/build/x64-debug`.
4. Run it: `.\out\build\x64-debug\RavenEngine\RavenEngine.exe --game MyGame`.

Keep the C++ namespace `Arena` for now: scene files name components by their full name (`Arena::CraftComponent`), and a host runs one game at a time, so the copy's names cannot clash. To rename a component or its namespace later, list the old name with `RAVEN_COMPONENT_ALIASES` beside `RAVEN_COMPONENT`, and scenes keep loading ([SceneWorkflow.md](SceneWorkflow.md)).

How games are written (systems, components, one file per object or screen) is in [GameServicesDesign.md](GameServicesDesign.md) and [CodingRules.md](CodingRules.md); the scene format and tools in [SceneWorkflow.md](SceneWorkflow.md).

## 6. Package a game for players

A build profile in `BuildProfiles/` names the game, its scenes and the window title; see [PlayerBuild.md](PlayerBuild.md). From the developer prompt:

```powershell
python scripts/BuildPlayer.py --preset x64-release --profile arena
```

This prints the prerequisites players need, then two folders:

- `out/player/windows-x64/arena/`: the package. Copy the whole folder to a player's machine and start `Arena.exe`. It runs from any folder, read-only ones included, and its `README.txt` tells players what they need and what to send when it crashes.
- `out/player/windows-x64/arena.symbols/`: the PDB files of exactly this build. Keep them with the build and never ship them: they turn a player's crash dump into call stacks with source lines.

To sign the executables for a public release, add `--sign-command` with your own certificate; see [PlayerBuild.md](PlayerBuild.md#sign-a-release).

## 7. When something goes wrong

- **Configure fails with no compiler:** the prompt is not a Visual Studio developer prompt for x64.
- **`Vulkan` not found:** install the Vulkan SDK and open a new prompt, so `VULKAN_SDK` is set.
- **The engine reports "Game contract changed: rebuild and restart the host":** an engine header or build file changed; stop the engine, build, start again.
- **A game edit does not reload:** the warning panel and the log show the build's first errors (up to five); the whole output is in `out/build/x64-debug/RavenEngine/GameBuild/<game>/AutoBuild.log`.
- **The engine stopped:** its log and crash report are in `out/User/<game>/` (development) or the data folder that the player's `README.txt` names, `%LOCALAPPDATA%\RavenEngine\<game>\` unless its profile sets `dataFolder` (players). Open `crash.dmp` in Visual Studio with the build's symbols.
