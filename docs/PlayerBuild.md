# Build a RavenEngine player folder

A player folder is what a game ships: the game's executable, `RavenCore.dll`, the game module, its staged content, the licenses and a player `README.txt`. From a Visual Studio x64 developer prompt with Python 3, CMake, Ninja and the Vulkan SDK available:

```powershell
python scripts/BuildPlayer.py --preset x64-release --profile arena
```

The command builds the Release preset, then publishes two folders:

- `out/player/windows-x64/arena/`, the package. Copy the whole folder and start `Arena.exe`. The first scene of the profile opens. The game module loads in place, with no copy and no file watching, so the folder may be read-only. Settings, saves, logs and crash reports go to the profile's data folder under `%LOCALAPPDATA%`, `RavenEngine\<game>` unless the profile names one (review amendment AA2-HR-05; docs/ReleaseDesign.md, R1, R2 and C9). Developer keys (F3 to F10, Ctrl+F5, Ctrl+F9) do nothing in a player, and its log omits their list.
- `out/player/windows-x64/arena.symbols/`, the PDB files of the host, `RavenCore` and the game module, for exactly these binaries. They never go into the package. Keep them with the build: they turn a player's crash dump into call stacks with source lines.

Each folder is assembled in an empty staging folder and replaces the previous one only after every check passes, so a removed level or file never lingers, and a failed build leaves the previous package as it was.

## Profiles

Build profiles live under `BuildProfiles/<name>.json`:

```json
{
  "game": "Arena",
  "title": "Arena",
  "executable": "Arena",
  "scenes": [ "ef01d1ef-83d0-4c29-8358-cee13d7fdd56" ],
  "assets": []
}
```

| Field | Meaning | Default |
| --- | --- | --- |
| `game` | The game root under `Games/` | The default game, `RAVEN_DEFAULT_GAME` (Samples) |
| `title` | The window title players see | The game's name |
| `executable` | The executable's name, without `.exe` | The game's name |
| `scenes` | Scene UUIDs from the game's `Content/Project.ravenproject`, in order; the first opens at start | Required |
| `assets` | Further asset UUIDs that the game loads by ID outside its scenes | None |
| `dataFolder` | The player's data folder under the OS per-user folder (`%LOCALAPPDATA%` on Windows): one to three names, such as `"MyStudio/MyGame"`. Settings, saves, logs and crash reports go there | `RavenEngine/<game>` |
| `cppRuntime` | `prerequisite`: players have the Visual C++ runtime installed. `bundled`: the package carries it ([below](#the-visual-c-runtime)) | `prerequisite` |

The packager follows each scene's `AssetRef` fields (meshes, materials, textures, sound events and their clips) and stages everything they reach. It writes a generated `Content/Project.ravenproject` (`raven-project 3` with `content index`), so a player never scans its folders. Material shaders written in HLSL are compiled to SPIR-V for the player. Levels outside the profile stay available in development. `public-preview` packages Samples' Puzzle and Collection levels, and `arena` packages Arena.

Choose `dataFolder` before a game's first release and never change it afterwards: a player's settings and saves stay in the old folder, and the game would start without them. Use your studio's and game's names, since players see the folder: the player `README.txt` and the crash message name it. Each name may use letters (any script), digits, spaces, hyphens, underscores and periods, at most 64 characters, with no space or period at either end; Windows' reserved names (`CON`, `NUL`, `COM1` and the like) fail the build. Development runs keep using `out/User/<game>/`.

The folder's marker, `RavenPlayer.ravenlaunch` (`raven-player 3`), names the game, the title and the data folder; the host reads it to know it is a player, and refuses a data folder that would leave the per-user folder.

## What players need

Before publishing, the packager reads the import tables of every executable and DLL in the package. Each DLL they import must be in the package, be part of Windows, or be one of the named prerequisites, which it prints:

- the Vulkan loader, installed with the graphics driver;
- the Microsoft Visual C++ Redistributable (x64). It is in System32 on most machines only because some installer put it there, so it is a prerequisite, not part of Windows.

A debug runtime or any other DLL a clean Windows machine lacks fails the build. The player `README.txt` (from `docs/WindowsPlayerReadme.txt`) lists the same prerequisites. A game's own native DLLs go beside the executable ([EngineModules.md](EngineModules.md)).

### The Visual C++ runtime

Every executable built with MSVC needs Microsoft's C++ runtime DLLs (`vcruntime140.dll`, `msvcp140.dll` and a few others). Choose per profile how players get them, by where the game is distributed (owner decision C8, docs/ReleaseDesign.md):

- **`prerequisite`** (the default): players have it installed, centrally in System32, where Windows Update patches it. Microsoft recommends this. Choose it when a store or an installer installs the runtime: on Steam, tick Visual C++ under Redistributables in the app's Installation settings, and Steam installs it on first launch only when it is missing. An installer you build should run Microsoft's Redistributable.
- **`bundled`**: the package carries the runtime DLLs it imports, copied from the redistributable folder of the Visual Studio toolset that built it (CMake's `InstallRequiredSystemLibraries` finds them), so they are at least as new as the code needs. Windows loads them from the game's folder first. Choose it for a plain folder or zip that players download and start. Microsoft's Visual Studio license allows shipping these files. The copies are never patched by Windows Update: to pick up a runtime security fix, update Visual Studio and rebuild the package. The packager prints which DLLs it bundled; they keep Microsoft's signature and `--sign-command` skips them.

Unreal (its app-local prerequisites option) and Unity (its Copy Visual C++ runtime libraries setting) offer the same choice. The Universal CRT (`ucrtbase.dll`) is part of Windows 10 and 11 and is never bundled.

## Sign a release

Unsigned executables show Windows SmartScreen's "unknown publisher" warning when downloaded. Signing is the publishing developer's step, with their own certificate (owner decision O3, docs/ReleaseDesign.md). Pass the signing command, with `{file}` where the file goes:

```powershell
python scripts/BuildPlayer.py --preset x64-release --profile arena --sign-command "signtool sign /fd SHA256 /tr http://timestamp.example.com /td SHA256 /f MyCertificate.pfx /p <password> {file}"
```

`signtool` comes with the Windows SDK and is on PATH in a developer prompt. Every executable and DLL is signed after staging and before the package is replaced. A failed signature fails the build and keeps the previous package; the message names only the file, since the command may hold a password. Use your certificate provider's timestamp server, so signatures stay valid after the certificate expires. A cloud signing service works the same way: pass its signing command.

On macOS, sign with a Developer ID Application certificate, which comes with the paid Apple Developer Program, and turn on the hardened runtime that notarization requires:

```sh
python3 scripts/BuildPlayer.py --preset macos-release --profile arena --sign-command 'codesign --force --options runtime --timestamp --sign "Developer ID Application: Your Name (TEAMID)" {file}'
```

Every executable and library in the package must carry that one identity: under the hardened runtime, macOS loads only libraries signed by the same team, so an ad-hoc or self-signed player with the hardened runtime does not start. Then notarize, so a downloaded copy opens without Gatekeeper's warning:

1. Store the notarization login once: `xcrun notarytool store-credentials <name>` asks for the Apple ID, the team ID and an app-specific password and keeps them in the keychain.
2. Zip the folder and submit it: `ditto -c -k --keepParent out/player/macos-arm64/arena arena.zip`, then `xcrun notarytool submit arena.zip --keychain-profile <name> --wait`. Ship the files that were submitted; signing them again needs a new submission.
3. The player is a plain folder, and `xcrun stapler` attaches the ticket only to apps, disk images and installer packages, so Gatekeeper fetches it online the first time a downloaded copy opens. For players who may be offline, put the folder on a disk image (`hdiutil create`), sign and notarize the image, and staple it.

## Select a platform

`--preset` selects the native CMake toolchain, architecture and build configuration; `--profile` selects the game and content independently. The packager uses the files the configured CMake backend declares (`cmake/RavenPlayer.cmake`), so a new platform supplies its executable, libraries and prerequisites through that backend and reuses the profiles. Each verified platform has its dependency check: imported DLLs on Windows, loaded libraries and run paths on macOS.

Windows x64 Release and macOS arm64 Release (`macos-release`, 2026-12-06) are the verified player backends; Linux presets remain development presets (M4). A macOS player differs where the OS does ([MacOSBuild.md](MacOSBuild.md#players)):
- It carries the Vulkan loader and MoltenVK with their manifest under `vulkan/icd.d/`, since a Mac has no Vulkan runtime. Their Apache-2.0 texts must be in `ThirdParty/VulkanRuntime/` before it builds.
- The executable has no extension, the run paths become `@loader_path`, and images the packager changes are signed again ad hoc. `--sign-command` signs with the developer's identity instead, and notarization follows ([Sign a release](#sign-a-release)).
- Symbols are dSYM bundles made from each binary's debug map, in the same `<profile>.symbols/` folder.
- The README is `docs/MacPlayerReadme.txt`, and the data folder is under `~/Library/Application Support`.

## Verification

- 2026-12-07, macOS arm64: a throwaway self-signed identity, in a keychain deleted afterwards, signed all five images of `public-preview` through `--sign-command`; each verified, and the player started, presented and activated its game module. A missing identity failed the build (exit code 1, naming only the file) and left the previous package byte-identical. The hardened runtime and notarization need a Developer ID and are not checked: an ad-hoc signed copy with the hardened runtime is refused at launch, because its libraries have no team ID.
- 2026-11-28 (docs/ReleaseDesign.md, R6): the Arena package was copied to a path with spaces, in a folder where the user cannot create or change files, and started from `C:\` with only Windows on PATH. It ran with the title "Arena", wrote its log to `%LOCALAPPDATA%\RavenEngine\Arena\Logs`, closed with exit code 0 and left its folder unchanged. A test certificate signed all three binaries, and a wrong password failed the build without touching the previous package. `public-preview` replaced its older folder.
- 2026-11-21: the first public preview was copied to a path with spaces and launched from another working directory with the developer tool paths removed, and both levels completed and restarted. A private level added in an isolated build was included once explicitly, then removed with its mesh by the next build of the public profile. An unknown scene UUID failed staging and kept the previous player's files.
- The clean-machine run is part of the M7 exit check (docs/ReleaseDesign.md, R8).
