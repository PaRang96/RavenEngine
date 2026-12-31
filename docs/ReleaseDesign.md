# M7 — Quality and release: design note

Status: **decided 2026-11-28** (owner decisions O1–O4; D1–D8 delegated). Built directly, step by step, with one joint review at the end (O1). **Accepted by the owner in the joint review on 2026-11-30**, with C3, C6, C8 and C9 decided and the other choices confirmed as built (section 6). Still open: the Visual Studio breakpoint hand check (R3) and the clean-machine run (O4), both skipped by the owner for now.

M7's roadmap exit is: *another developer can clone, build, run, modify and package a game on any supported platform from the documentation alone.* Under planning decisions 9 and 21, Windows exits M7 here. The macOS and Linux parts of the same exit are collected in M4 and follow through the platform interfaces. The decisions that the [future-decisions note](FutureDecisions.md#10-m7--quality-and-release) set before M7 (FD-42 to FD-45) are settled below. Only the ones that cost money, change what players see, or depend on the owner's hardware go to the owner. The rest are delegated, judged by business alignment and expandability.

## 1. What already exists (checked 2026-11-28)

- **Player folder.** `scripts/BuildPlayer.py --preset x64-release --profile public-preview` builds `out/player/windows-x64/public-preview/` in an empty staging folder and replaces the old output only after its checks pass ([PlayerBuild.md](PlayerBuild.md)). The game DLL loads in place with no copy and no watcher, so the folder can be read-only. Player data goes to the OS per-user folder (AA2-HR-05, review amendments). This settles FD-43 as option (b).
- **Licenses.** Every vendored library's license and the fonts' OFL files are staged into `Licenses/` (`cmake/RavenContent.cmake`), with a player `README.txt` (`docs/WindowsPlayerReadme.txt`).
- **Content selection.** A profile lists scenes by ID. The packager follows `AssetRef` fields to their assets (ASSET-05 step 1) and writes a `raven-project 3` content index, so a player never scans folders.
- **Fresh-clone build.** Windows CI builds Debug and Release from a clean checkout with warnings as errors, checks that the vendored copies are unmodified and that platform code stays encapsulated, and runs the CPU tests. The Linux job compiles only.
- **Errors.** `main` catches `std::exception` and `...`. `Log` keeps the last 32 problems for the on-screen overlay.

## 2. What is missing (checked 2026-11-28)

| Gap | Evidence | Who is affected |
| --- | --- | --- |
| Logs go only to the console. A player started from Explorer leaves no trace. | `Log.cpp:48` writes to `std::cerr` under one mutex taken every frame (AA2-PERF-08). | Testers, support |
| No crash handler and no crash dump. Release symbols are not kept per build. | No `SetUnhandledExceptionFilter` or `set_terminate` anywhere (AA2-CORE-05 step 5). | Testers, support |
| The player's window title is "RavenEngine", and players log the developer key list. | `RavenEngine.cpp:214`, `:226` (AA2-CORE-05 steps 1 and 4). | Players |
| No assertion macro. The debugger breakpoint across a reload was never checked. | No `RAVEN_ASSERT` definition; the TODO item under pre-M6 hardening is open. | Developers |
| No sanitizer or static-analysis configuration. | No preset or CI job. | Developers |
| Players run the FBX and PNG importers at load. | Packages ship raw source files (ASSET-05 step 2, FD-35). | Players' load times |
| A player packages only the default game (Samples). | `BuildPlayer.py:131`. Arena cannot be packaged. | Game makers |
| A game cannot ship its own native DLL. | `Win32GameModule.cpp:23` searches only the load folder and System32 (AA2-HR-07). | Game makers |
| The README is out of date: it describes 2D, the abstract `Component` parent and the old F4 flow. `PlayerBuild.md` still names F4. | `README.md`, `PlayerBuild.md` | New developers |
| No clean-machine run of a package, and no walk-through of the exit from the documentation alone. | `PlayerBuild.md`, verification section | The exit itself |

## 3. Decisions

### Owner decisions (cost, player-visible, or the owner's hardware)

| # | Question | Recommendation |
| --- | --- | --- |
| O1 | How M7 is built: all of it directly, with one joint review, as in M5, M6B and M6C? | Yes. *Decided 2026-11-28 (owner, A): all of M7 directly, verified step by step, one joint review at the end; nothing is pushed without the owner's approval.* |
| O2 | Crash reports: kept on the player's machine (a log file plus a crash dump), or sent to a crash-reporting service? | On the player's machine only. Each game may add a service later. *Decided 2026-11-28 (owner): on the player's machine; when needed, players send the crash report and logs to the game's developers themselves. So the files must be easy for a player to find and send (R1, R2).* |
| O3 | Code signing of the player executable. Unsigned players show Windows SmartScreen's "unknown publisher" warning. | Not now. Add a signing hook in packaging, off by default; buy a certificate when the first game ships publicly. *Decided 2026-11-28 (owner): no signing now. Signing is each publishing game developer's job, with their own certificate, so the engine prepares for it: packaging takes a signing step that a game developer configures, and the documentation explains it (R6, R7).* |
| O4 | The clean-machine run: which machine? | A second Windows PC with a Vulkan GPU if the owner has one; otherwise a fresh local Windows account on the laptop with the developer tools removed from PATH, recorded as a partial check. *Decided 2026-11-28 (owner, B): a fresh local account on the laptop, recorded as a partial check. Packaging also gains a dependency check that every DLL the package imports is shipped in it or is part of Windows. The owner creates the account and its password at R8.* |
| O5 | Keep the content cook (R5) in M7, though it would save under 1 ms today? | Drop it and build it on a trigger. *Decided 2026-11-28 (owner, A): dropped from M7; the trigger is recorded in the roadmap. The trigger came with LODs: since 2027-01-01 packages ship their meshes made ([CrowdsDesign.md, section 24](CrowdsDesign.md#24-lod-layer-3-the-derived-data-store-2027-01-01)).* |

### Delegated (recorded for the owner's confirmation)

| # | Choice | Reason |
| --- | --- | --- |
| D1 | **FD-42:** the player stays a folder of loose files (option a). Installers and store uploads belong to each game. | It fits the staged, atomic packaging. Stores such as Steam take a folder. No load-time measurement asks for an archive, and an archive reader can be added behind the content index later. |
| D2 | **FD-43:** in-place load, already built (option b). | Settled by AA2-HR-05. |
| D3 | **FD-44, analysis:** an `x64-asan` preset (MSVC AddressSanitizer) that runs the CPU tests, as a non-blocking Windows CI job; MSVC code analysis (`/analyze`) as an informational preset; the Linux sanitizers when M4 links and runs Linux. | Free tools in the toolchain the project already requires. No download. Not a gate, so a false positive never blocks a push. |
| D4 | **FD-44, crash data:** on a crash, the Windows backend writes a minidump with `MiniDumpWriteDump` from the system's `dbghelp`, plus the log tail, to the user-data folder. Packaging keeps each build's PDBs in a separate `Symbols/` folder that is not shipped. Other platforms get a log-only fallback behind the same `Platform` seam. | Enough to diagnose a tester's crash without a service (O2). |
| D5 | **FD-45, compatibility after v1:** rely on the self-describing format (unknown fields skipped, new fields defaulted, renames through aliases), and give container-level breaks a converter (`RavenSceneTool upgrade`) before the old reader is deleted. | What the format already does. One reader in the engine at a time. |
| D6 | ~~**FD-35, cooked content:** `stage-player` writes the decoded meshes and textures, keyed by the importer version, and players read those.~~ *Revised by the owner on 2026-11-28 (O5, A): not in M7.* | Measured in R5: the importers take 0.45 ms for everything both games ship. The cook comes with its trigger instead: a game whose import time shows in loading, or the first block-compressed texture format, which needs an offline step anyway. |
| D7 | A profile names its game (`"game": "Arena"`), and an Arena profile is added. | The exit says "package a game", not only the default one. |
| D8 | The player's window title comes from the project's game name, and the developer key list is logged only when developer input is on. | AA2-CORE-05 steps 1 and 4, with the obvious default. |

## 4. Step order

Each step is verified before the next one starts, as in M6B.

1. **R1 — Logging and player diagnostics.** A logger thread drains a bounded queue to the console and to an optional file sink in the user-data folder, which keeps the last few runs (AA2-PERF-08, AA2-CORE-05 step 3). The developer key list is logged only with developer input (D8); the window title moves to R6, where the package records its game.
2. **R2 — Crash handler.** `Platform::InstallCrashHandler` covers unhandled exceptions, `std::terminate`, pure virtual calls and invalid CRT parameters. On Windows it writes a minidump and flushes the log. Release builds write PDB files; packaging keeps them beside the package in R6, where the packager is reworked once (D4). Because players send the files by hand (O2), the dump and the log of that run sit together in one `Crashes/<date-time>/` folder under the user-data folder, the log says where, and the player `README.txt` explains what to send. Check: a forced crash in a probe game writes a dump that opens in Visual Studio with source lines.
3. **R3 — Assertions and the debugger workflow.** `RAVEN_ASSERT` for invariants: in Debug it logs, breaks into an attached debugger and stops; in Release it compiles out. Check a breakpoint in game code across one auto-build reload, and document Edit and Continue against runtime reload (`EngineModules.md`).
4. **R4 — Sanitizers and analysis.** The `x64-asan` preset and its non-blocking CI job, and the `/analyze` preset, with the findings fixed or recorded (D3).
5. **R5 — Cooked content.** *Measured, then dropped from M7 (O5).* The importers' libraries take 0.45 ms for every file both games ship.
6. **R6 — Packaging any game.** A profile names its game and the player's window title (D8, the game's name by default), an Arena profile is added, the DLL search path includes the application folder (AA2-HR-07), and a signing step is added, off by default (O3). A game developer configures it with their own certificate and signing command; the packager signs every executable and DLL it ships (host, `RavenCore`, the game module) after staging and before the output is replaced, and a failed signature fails the build like any other check. It is verified with a self-signed test certificate made locally, which is never shipped.
7. **R7 — Documentation.** Rewrite the README. Add `docs/GettingStarted.md`, which walks through clone, build, run, modify and package in order. Refresh `PlayerBuild.md`, including a section for game developers on signing a release with their own certificate (O3).
8. **R8 — Exit check.** Follow `GettingStarted.md` from a fresh clone, word for word. Run the packaged Samples and Arena players from a read-only folder with no developer tools on PATH, and do the clean-machine run (O4). Check a forced crash's dump, the 50k steady state against M6B, and the tests and captures.

## 5. Exit checklist (Windows)

- [x] `GettingStarted.md` alone takes a fresh clone to a running, modified and packaged game (R8).
- [x] Players run from a read-only folder, with logs and crash dumps in the user-data folder (Arena checked in R6 and R8; Samples packaged).
- [x] A forced crash leaves a dump that opens with source lines from the kept symbols (R2, R8).
- [x] ~~Packaged players load cooked content~~: dropped by O5 after the import time was measured (0.45 ms).
- [x] The AddressSanitizer job runs the CPU tests. Analysis findings are fixed or recorded (R4).
- [ ] The clean-machine run is recorded (O4). *Skipped by the owner on 2026-11-28; it stays open. The packager's dependency check (R6) covers what a fresh machine would lack in the meantime.*
- [x] No regression: the tests, the six captures and the 50k steady state against M6B (R8).

## 6. Joint review guide (2026-11-28)

*Review held 2026-11-30: every choice below settled one by one; the hand check was skipped by the owner, who was away from the laptop, and stays open.*

**Built:** R1–R4 and R6–R8 on Windows, plus the two older defects the exit check found; R5 dropped by O5. The record per step is in section 7.

**Hand check (R3), about five minutes in Visual Studio:**
1. Start `out\build\x64-debug\RavenEngine\RavenEngine.exe` (Samples) and attach Visual Studio to it (Debug → Attach to Process, Native).
2. Open `Games/Samples/Source/Demo.cpp` and set a breakpoint on the first line of `MeshRotationSystem`; it hits every frame. Continue (F5) and remove nothing.
3. With the breakpoint still set but disabled (Ctrl+F9), change any line of `Demo.cpp`, for example a comment, and save. Wait for `Game module activated, generation 2` in the log.
4. Enable the breakpoint again: it hits in the new module.

**Choices made without asking (delegated: business alignment and expandability), for your confirmation:**

| # | Choice | Why |
| --- | --- | --- |
| C1 | Log and crash-folder times are UTC; ten runs of logs and ten crash reports are kept per game. **Confirmed by the owner, 2026-11-30, as built.** | Reports sent from any time zone compare directly; bounded disk use. Unreal also logs UTC by default. A per-game count can be added later without changing the default. |
| C2 | Past 8,192 waiting log lines, further lines are dropped and counted, never waited for. **Confirmed by the owner, 2026-11-30, as built.** | A log flood never stalls a game thread, and the logged count shows a developer that a flood happened. |
| C3 | A crash ends the game at once after the report, without Windows Error Reporting's dialog; players see Raven's message naming the folder. **Owner decision, 2026-11-30 (option 4):** the message asks "Open the folder now?", and Yes shows the report folder selected in File Explorer. | One clear message pointing to what to send (O2). The folder is under the hidden `AppData`, so one click to it is what lets players send it themselves; Unreal's crash window does the same job with an upload, which O2 rules out. Nothing goes to Microsoft. |
| C4 | `RAVEN_ASSERT` is checked in Debug and compiled out in Release. **Confirmed by the owner, 2026-11-30, as built.** | The usual split (Unreal's `check`, Unity's `Debug.Assert`, C++ `assert`); FD-06's tiers keep data errors and misuse out of it, handled in every build. A second, always-checked kind (Unreal's `verify`) can be added later without changing this one. |
| C5 | Release builds write PDB files, kept beside each package. **Confirmed by the owner, 2026-11-30, as built.** | Readable crash dumps; the generated code is unchanged. A symbol-store option for the packager, which archives every release's PDBs where Visual Studio finds them, is a follow-up once a game has several public versions. |
| C6 | AddressSanitizer covers the CPU tests only; its CI job reports without blocking. **Owner decision, 2026-11-30 (option 3):** the job becomes blocking once it has passed ten runs on GitHub. | The engine itself cannot run under MSVC's sanitizer with the GPU driver. Non-blocking first proves the tool reliable on GitHub's runners; blocking afterwards keeps memory errors in the tested code from landing unnoticed. Running the engine under a sanitizer (Clang's, for example) is a separate study when renderer memory errors become a concern. |
| C7 | A package's executable and window title default to the game's name. **Confirmed by the owner, 2026-11-30, as built.** | What a player expects; the profile can set both. Not built yet, and seen by players: the game's icon on the executable and the window, and the executable's version details (product, company, version), which Unity and Unreal set from project settings; a follow-up before a game's first release. |
| C8 | **Owner decision, 2026-11-28 (option C):** a profile chooses how players get the Visual C++ runtime. `"cppRuntime": "prerequisite"`, the default, keeps it a prerequisite; `"bundled"` ships the DLLs the package imports, from the toolset that built it ([PlayerBuild.md](PlayerBuild.md#the-visual-c-runtime)). | The installed runtime is patched by Windows Update, as Microsoft recommends, and Steam or an installer provides it; a downloaded folder or zip needs the bundle. Unreal and Unity offer the same opt-in. Linking the runtime statically is ruled out: the host, `RavenCore` and game DLLs share C++ objects and memory, which separate static runtimes break, and hot reload unloads a game DLL with its runtime. |
| C9 | **Owner decision, 2026-11-30 (option B):** a profile's `"dataFolder"` names the player's data folder under the OS per-user folder, such as `MyStudio/MyGame` (one to three names); without it, `RavenEngine\<game>` as before ([PlayerBuild.md](PlayerBuild.md#profiles)). The marker carries it (`raven-player 3`), and the player README names the real folder. | Players see the folder, and Unity, Unreal and Godot each name it after the studio or the game. It must be chosen before a game's first release, since renaming it loses players' saves, so it is in place before anyone ships. It completes FD-33's planned `<Studio>\<Game>` location. |

**Open:** the clean-machine run (O4, skipped for now); the macOS and Linux parts of M7 (M4).

## 7. Implementation record

### R1 — Logging and player diagnostics (2026-11-28)

- `LogSession` (`Raven/Core/Log.hpp`) runs one logger thread for a run of the host. `Log` formats the line, adds a warning or error to the on-screen history, queues the line and returns; the thread writes batches to the console and to `<user data>/Logs/<UTC start>.log`, flushing the file after each batch. Without a session (tools, tests), `Log` writes to the console itself as before. The console format is unchanged; file lines add a UTC time, so logs sent from any time zone compare directly.
- At most 8,192 lines wait; past that, lines are counted and the count is logged, so a flood never stalls a logging thread. Ten runs are kept per folder, this run's included. A file that cannot be made, or a write failure, leaves the console path working and says so once.
- The host starts the session as soon as the user-data folder is known, and the session outlives `main`'s handlers, so their last lines reach the file. The determinism check has no user data and writes no file. The developer key list is logged only with developer input.
- Checked: Samples in Debug closed normally wrote all 19 console lines to the file, after a header line. With twelve older files present, one run left the newest ten.

### R2 — Crash handler (2026-11-28)

- A new platform area, Diagnostics (`Private/Platform/PlatformDiagnostics.hpp`, in the [port contract](PlatformHandoff.md#port-contract-2026-11-27)), with the capability `CrashDumps`. Windows implements it in `Win32Diagnostics.cpp`; macOS and Linux take `Fallback/FallbackDiagnostics.cpp`, which installs nothing, so a crash there leaves the log written so far.
- `LogSessionDesc::CrashFolder` installs the handler for the session; the host passes `<user data>/Crashes`, and `ShowCrashMessage` for players. The Windows handler catches unhandled exceptions (an unfiltered SEH filter), `std::abort` (a process-wide SIGABRT handler, which every `std::terminate` reaches, on any thread), pure virtual calls and invalid C runtime arguments; the last three raise Raven's own exception codes, so the same filter sees the stack that called them.
- A writer thread started at install does the work while the crashed thread waits, because a crashed thread may have no stack left (a stack overflow). The writer runs in the crashed process and allocates (paths, the report folder, `MiniDumpWriteDump` itself), so a crash inside the allocator with the heap lock held stalls it until the 60 s timeout ends the process without a report; only a writer in another process would remove that limit (corrected 2026-12-05, CQ2-BLD-07). It makes `Crashes/<UTC time>/` (ten kept), writes `crash.dmp` with `MiniDumpWriteDump` (stacks and the memory they reach, thread and module lists: about 110 KB for the probe), and copies this run's log there with the lines still queued, the last 32 warnings and errors (CQ2-CORE-04) and a closing crash line, such as `Crash: access violation writing address 0x0 (exception 0xC0000005) at CrashProbe.exe+0x21E7`. A player then sees a message naming the folder and asking them to send it to the game's developers (O2). The process ends at once with the exception code, without Windows Error Reporting's dialog. With a debugger attached, Windows hands the crash to the debugger instead.
- FD-06's fatal tier in player builds (2026-12-05, CQ2-CORE-03, delegated and named for the joint review): an exception that ends the engine (an engine invariant, device loss, out of memory) used to reach `main`'s handlers, which logged it and returned 1, so the player's window closed with no message. Now a player build logs it and calls `std::abort`, so the handler above writes the report and shows the unchanged C3 message; development runs still return 1. The dump shows `main`'s handler, not the throw site, because the unwinding that saves user data (FD-33) has already run; the logged message names the cause.
- Release builds write PDB files (`RAVEN_DEBUG_INFO_CONFIGS` in `cmake/RavenBuildSettings.cmake`, used by the engine, the vendored libraries and games). `/OPT:REF` and `/OPT:ICF` restore what `/DEBUG` turns off, so Release code is unchanged.
- Not covered, by Windows' design: fail-fast exits (`__fastfail`, stack-cookie and control-flow-guard failures, some heap corruptions) skip every in-process handler; Windows Error Reporting's per-machine LocalDumps setting catches those, and is the developer's choice.
- Checked with an ignored probe linked to the Release RavenCore: an access violation, an uncaught exception, `std::abort`, an exception leaving a thread, a pure virtual call, a stack overflow, an invalid C runtime argument and a failed `RAVEN_ASSERT` each wrote a report. Every dump opened with the Windows debugger engine (`dbgeng`, part of Windows) and showed the full call stack with source lines from the Release PDBs, for example `CrashProbe!Crash [CrashProbe.cpp @ 36]` above `main`, and `RavenCore!Raven::FailAssertion [Log.cpp @ 222]` above the asserting line. The player message appeared with the "Crash report" title.

### R3 — Assertions and the debugger workflow (2026-11-28)

- `RAVEN_ASSERT(condition, message)` (`Raven/Core/Assert.hpp`) checks invariants. When it fails, it logs the expression and message as an error, stops in an attached debugger (`Platform::BreakIntoDebugger`), then calls `std::abort`, so the crash handler writes a report: a broken invariant ends the process, as FD-06 says. Builds with `NDEBUG` (Release) skip the check without evaluating the condition. Bad data and API misuse are not asserted; they keep FD-06's placeholder and throw tiers.
- The debugger workflow. An ignored probe ran the Debug host under the Windows debugger engine and set a source-line breakpoint in `Games/Samples/Source/Demo.cpp`. The debugger found the PDB of the module's copy in `.raven-game-1` and bound the line to `Samples!Samples::MeshRotationSystem`. The engine then stalled under the scripted debugger while its first game build started, in three runs, so the probe never saw the breakpoint hit or the reload. That is a limit of the script, not of the engine. The rest of this check is a hand check in Visual Studio at the joint review: attach to the Debug host, set a breakpoint in a game system, see it hit, save an edit to that file, and see it hit again in the new module.

### R4 — Sanitizers and analysis (2026-11-28)

- `RAVEN_SANITIZE=address` and `RAVEN_ANALYZE=ON` (`cmake/RavenBuildSettings.cmake`), behind the presets `x64-asan` and `x64-analyze`, and passed on to the game modules' child builds. The sanitizer build drops `/RTC1` and incremental linking, which AddressSanitizer cannot use, and so builds without Edit and Continue (`RAVEN_EDIT_AND_CONTINUE`). Analysis covers Raven's own targets and the game modules; headers included with angle brackets (the standard library, Vulkan, vendored libraries) are left out.
- Windows CI runs `x64-asan` beside Debug and Release, with `continue-on-error`, so a finding reports without blocking (D3).
- **AddressSanitizer:** all 535 compile commands carry `/fsanitize=address`, and the 8 CPU tests pass under it with no report. The engine itself does not run under MSVC's AddressSanitizer on the laptop: in both Samples and Arena, startup stops after pipeline creation with `Failed to commit shadow memory ... VirtualAlloc failed with 0x1e7`, the sanitizer failing to shadow memory that the GPU driver maps. So AddressSanitizer covers the CPU tests, as D3 planned; the Linux sanitizers in M4 get a second view of the same code.
- **Code analysis:** every Raven source (105 files in the main build, 20 in the game modules) was analyzed; 12 findings, none a defect, none in game code:
  - C6336 (×4, `ArenaTool.cpp:235`, `SamplesTool.cpp:278`, `PhysicsBenchmark.cpp:63` and `:216`): `(x + y) % 2 ? a : b` reads as intended.
  - C6011 (`ContentIndex.cpp:123`): `fail` always throws; the analyzer does not follow the lambda.
  - C28020 (`PngFileWatch.cpp:32`, `GameSession.cpp:140`): the indexes are provably in range (a 256-step loop, a `% size()`).
  - C28020 (`RenderWorld.cpp:657`): a shader's texture parameters index four slots; `ShaderInterface.cpp:347` rejects a shader that declares more than four.
  - C6262 (`Application.cpp:369` at 20 KB; `AudioVoicesTests.cpp:42` and `:68` at 73 KB; `UserDataTests.cpp:137` at 23 KB): large stack frames on threads with 1 MB stacks.

### R5 — Cooked content: measured, not built (2026-11-28)

An ignored probe timed the libraries behind the importers, ufbx for FBX and stb_image for PNG, on every file the player packages ship, best of 50 loads each, in Release: Cube.fbx 0.05 ms, Sphere.fbx 0.11 ms, Cart.fbx 0.07 ms and each 375-byte PNG 0.02 ms, 0.45 ms in all. A cook would save under a millisecond, so the owner dropped it from M7 (O5). It comes with its trigger instead, recorded in the roadmap.

### R6 — Packaging any game (2026-11-28)

- **Profiles** (`BuildProfiles/<name>.json`) may name `game`, `title` and `executable`, each defaulting to the game's name; a profile without `game` packages the default game (`RAVEN_DEFAULT_GAME`), so `public-preview` still packages Samples. `arena.json` packages Arena. `PlayerInputs.txt` now lists every game's module and PDB, and the host's and core's PDBs.
- **The marker** `RavenPlayer.ravenlaunch` is `raven-player 2` with the game and the window title, which the host reads (D8). The packager still replaces a folder with a version 1 marker.
- **The executable** is named after the game by default (`Arena.exe`), the window title is the profile's title, and a player logs no developer key list.
- **Symbols** go to `out/player/<platform>/<profile>.symbols/` (the host's, `RavenCore`'s and the game's PDB), published with the same staging and replacement rules as the package and never inside it (D4).
- **Dependency check** (O4): every DLL that the package's executables and DLLs import, directly or delay-loaded, must be in the package, be part of Windows (in System32, API sets included), or be a named prerequisite: the Vulkan loader, or the Visual C++ runtime, which is in System32 on most machines only because an installer put it there. Debug runtimes always fail. The packager prints the prerequisites it found, and the player README lists them.
- **Signing** (O3): `--sign-command "<command with {file}>"` signs every executable and DLL after staging and before the package is replaced. A failure fails the build and names only the file, since the command may hold a certificate password.
- **Game DLLs:** the game module's loader also searches the application folder (AA2-HR-07), where development and players both keep a game's own native DLLs ([EngineModules.md](EngineModules.md)).
- **The player README** (`docs/WindowsPlayerReadme.txt`) is rewritten for any game: the read-only folder, the prerequisites, and where crash reports are and what to send (O2). The old one named F3 and F4, a writable folder and XAudio2.
- Checked:
  - The Arena profile built and printed two prerequisites: the C++ runtime (its first run caught `msvcp140_2.dll` and `msvcp140_atomic_wait.dll`, which a fixed list had missed) and the Vulkan loader.
  - The Debug `RavenCore.dll` fails the check with its debug runtimes, and the Release one passes.
  - Copied to a folder whose path has spaces and where the user cannot create or change files, and started from `C:\` with only Windows on PATH, Arena ran with the title "Arena", wrote its log to `%LOCALAPPDATA%\RavenEngine\Arena\Logs`, closed with exit code 0 and left the folder unchanged.
  - A self-signed test certificate, made as a file without touching the certificate store and deleted afterwards, signed the three binaries; Windows reports each signed by it. A wrong password failed the build, kept the previous package and left no staging folder.
  - `public-preview` replaced its version 1 folder and packaged Samples as `Samples.exe`.

### R7 — Documentation (2026-11-28)

- `README.md` is rewritten: what the engine is and where it stands, the tested tool versions, the build and checking presets, the layout, how host, contract, ECS, content, rendering, services and diagnostics fit together, and a map of the design notes. The old one described 2D, the abstract `Component` parent and the F4 sample flow.
- `docs/GettingStarted.md` is new: tools, clone and build, the two games and their keys, changing a game while it runs (what reloads and what needs a restart), starting a game by copying Arena, packaging, and the usual failures. It is the walk-through the exit check follows.
- `docs/PlayerBuild.md` is rewritten for the R6 packager: profile fields, symbols, the prerequisites check and signing a release with the developer's own certificate (O3).
- `docs/EngineModules.md` gains the debugging notes (Edit and Continue against runtime reload, R3) and where a game's own DLLs go (R6).

### R8 — Exit check (2026-11-28)

- **The walk-through from a fresh copy.** The files a commit of this work holds (`git ls-files`, tracked and new: 2,918 files) were copied to an empty folder, and `GettingStarted.md` was followed step by step in a new developer prompt:
  - Configure 9 s, full Debug build 1 min 57 s, and `ctest --preset x64-debug` passed 9 of 9, the determinism check included. (The walk-through's first estimate, ten minutes, was corrected to the measured two.)
  - Samples ran in development; changing `FreeFlySpeed` from 4 to 12 activated generation 2 of the module 1.2 s after the save.
  - The copy of Arena as `MyGame`, with the two CMake lines changed, configured, built and ran its scene with `--game MyGame`. Renaming the namespace, which the first draft asked for, would have orphaned the scene's `Arena::` components; the walk-through now keeps it and points to aliases.
  - `BuildPlayer.py --profile arena` built Release, printed the two prerequisites and published the package and its symbols.
  - No compiler or linker warning in any of these builds, nor in the Release and sanitizer builds of the main tree.
- **A crash through a real package.** In the copy only, Arena's run system was given a null write behind an environment variable, and the package was rebuilt. The packaged player, started with only Windows on PATH, crashed, showed the player's message and left `%LOCALAPPDATA%\RavenEngine\Arena\Crashes\<time>\` with the log and a 555 KB dump. Opened with the Windows debugger engine using only the package and its `.symbols` folder, the dump shows `Arena!Arena::RunSystem [Run.cpp @ 95]` called from `RavenCore!Raven::GameModule::Impl::RunPhase [GameModule.cpp @ 427]`, the frame pipeline, and `Arena!main`.
- **No regression against M6B:**
  - The six captures are within tolerance of `m6b-b4-reference` (at most 426 pixels differ, by 1/255).
  - The live reload check passed in Debug with validation. In Release it failed once: the deliberately broken game build activated instead of failing. The cause is a defect older than M7, below; a rerun passed. The Release module rebuild takes 2.36–2.43 s with validation layers and 1.81–1.83 s without, against 2.39–2.43 s and 1.80–1.86 s in the FD-27 run before M7, so Release PDBs cost the reload nothing measurable.
  - The 50k benchmark, settled as in FD-27, three runs each at 165 FPS:

| 50k objects | CPU preparation, typical (p50) / slow (p95) | World pass p50 / p95 | Sync p50 / p95 | GPU p50 |
| --- | --- | --- | --- | --- |
| Every object, FD-27 | 2.27–2.40 / 2.74–2.88 ms | 0.67–0.73 / 0.93–1.02 ms | 0.53–0.54 / 0.66–0.70 ms | 2.95 ms |
| **Every object, M7** | **2.18–2.28 / 2.59–2.65 ms** | **0.65–0.67 / 0.86–0.90 ms** | **0.51–0.53 / 0.65–0.66 ms** | **2.95 ms** |
| One in five, FD-27 | 1.38–1.48 / 1.67–1.85 ms | 0.44–0.50 / 0.63–0.72 ms | 0.28–0.32 / 0.45–0.51 ms | 2.48–2.50 ms |
| **One in five, M7** | **1.35–1.37 / 1.60–1.65 ms** | **0.43–0.45 / 0.58–0.63 ms** | **0.27–0.30 / 0.44–0.45 ms** | **2.48–2.50 ms** |

- **Found by the exit check, older than M7.** Reported to the owner, who decided to fix both in M7 (2026-11-28):
  1. *A Vulkan validation warning in every Debug run:* "Vertex attribute at location 2 not consumed by vertex shader", three times at start. `Sprite.vert.hlsl` reads locations 0, 1 and 3, but the three sprite pipelines declare the shared vertex layout's four attributes. It came with B5 (`2d68e43`); the live-check logs show it from that evening on. Rendering is unaffected. *Fixed:* `VulkanColorPipeline` takes the vertex program's inputs from its fixed interface (`LitVertexInterface`, and `SpriteVertexInterface`, which moved to `LitShaderInterfaces`) and declares only those attributes, so the list is stated once. A validated Debug run of Samples logs no warning.
  2. *A game edit saved within two seconds of the previous build can activate the old code as a success.* The repository sits on an exFAT drive, whose modified times have two-second precision. The reload service sees the new content and starts a build, but Ninja compares times, finds the object as new as the source and only relinks. Any developer on an exFAT or FAT drive can hit it. *Fixed:* `BuildGame.cmake` already hashes every input. It now removes the object and scan result of each game source whose content changed, so Ninja recompiles it whatever the times say (free, since a changed source recompiles anyway), and rebuilds the module clean when a changed header was saved within two seconds of the last completed build. Reproduced first with direct builds in the fresh copy: a valid edit, a build, a broken edit at once, and a build that must fail; 3 of 20 broken builds succeeded with the old code. With the fix, 40 of 40 source trials and 10 of 10 header trials failed as they should.
- **After both fixes:** Debug and Release build with no warnings, the CPU tests pass in both, the six captures stay within tolerance, and the live reload check passes in Debug with validation (no validation warning besides the deliberate rejections) and in Release.
- **Still to do:** the hand check of a breakpoint across a reload in Visual Studio (R3), at the joint review. The clean-machine run in a fresh local account (O4) was skipped by the owner on 2026-11-28 and stays open.

### Joint review changes (2026-11-30)

- **C8, the Visual C++ runtime (owner, option C).** `"cppRuntime": "bundled"` in a profile ships the runtime DLLs the package imports, found by CMake's `InstallRequiredSystemLibraries` in the redistributable folder of the toolset that built it (`cmake/RavenPlayer.cmake` lists them in `PlayerInputs.txt`); the default, `"prerequisite"`, is unchanged. The dependency check accepts the shipped copies, and `--sign-command` leaves them with Microsoft's signature. *Checked:* the bundled Arena package carried five DLLs (`msvcp140`, `msvcp140_2`, `msvcp140_atomic_wait`, `vcruntime140`, `vcruntime140_1`, about 1.2 MB) and printed only the Vulkan loader as a prerequisite; started from `C:\`, it loaded all five from its own folder, not System32, and closed with exit code 0. The default package is unchanged, and an unknown value fails the build.
- **C9, the player data folder (owner, option B).** `"dataFolder"` names the folder under the OS per-user folder, one to three names checked for characters Windows accepts; the marker is `raven-player 3` with a `data` line, the host refuses any folder that would leave the per-user folder, and the packager writes the real folder into the player `README.txt`. *Checked:* a package with `Raven Test Studio/아레나 테스트` kept its profile and log there and named it in its README; a marker edited to `../Evil` stopped the player with an error and created nothing; the packager rejected `../Evil`, `CON`, four names and a name ending in a space; the Arena package still uses `RavenEngine\Arena`.
- **C3, the crash message (owner, option 4).** The player's message ends with "Open the folder now?" (Yes and No). Yes starts `explorer.exe /select,<report>` from the writer thread after the report is written, so the report folder is selected and ready to drag into a message; Explorer is a new process, and if it fails the message has already shown the path. The path is normalized to backslashes first, which `/select` needs: a folder given with forward slashes opened Explorer elsewhere until then. *Checked* with the crash probe linked to the Release RavenCore: Yes opened a new Explorer window on `Crashes` with the new report selected, No opened none, and both ended the process.
- **Found by the C9 check, older than M7: paths became text in the system code page.** Fourteen engine places turned a path into text with `path::string()`, which converts to the system code page (Korean on the test laptop) instead of the engine's UTF-8. Other scripts came out garbled in logs, and a character the code page lacks made it throw: an ignored probe confirmed that `string()` throws for `Trò chơi ạ 테스트` on this machine. Through the user-data line at start, a player whose folder or Windows user name holds such a character (a Korean name on an English Windows, say) would have stopped before its first frame. Reported to the owner, who decided to fix it (2026-11-30). *Fixed:* every one goes through `PathToUtf8` or the new `GenericPathToUtf8` (`Raven/Core/PathText.hpp`, public since 2026-12-02 so the host and game tools use the same helper). The two content signatures that hashed path text now hash UTF-8, which only changes their values for non-ASCII paths; both live only in memory. `RavenSceneTool` keeps `string()` for paths typed on its own command line, which come from the same code page and print back to the same console. *Checked:* Debug and Release build with no warnings; all nine tests pass; a package with `Raven Test Studio/Trò chơi ạ 테스트` ran, made the folder and logged it correctly.

### macOS follows R2 and R6 (2026-12-06)

The M4 port brings R2 and R6 to macOS on Apple silicon, without changing what Windows does ([MacOSBuild.md](MacOSBuild.md)):
- **R2:** `Platform/Mac/MacDiagnostics.cpp` covers the same crashes, invalid C runtime arguments aside (macOS has no such check). Faults reach a Mach exception port read by the writer thread, so a stack overflow on any thread is reported; `std::abort` reaches it through a SIGABRT handler. With no minidump on macOS, the report is `crash.txt`: every thread's stack, the loaded images with load addresses and UUIDs for `atos`, and the crash line. The message (C3) is a system alert whose Yes shows the folder in Finder. The report folders' names, the ten kept and the 60 s wait moved to `Platform/CrashReports.cpp`, shared by both handlers, so the Windows handler lost its copies and changed nothing else.
- **R6:** `macos-arm64` packages carry the Vulkan loader and MoltenVK, keep dSYM bundles in the symbols folder, rewrite run paths to `@loader_path`, and check every loaded library ([PlayerBuild.md](PlayerBuild.md)).
- **Checked:** every crash kind of the R2 probe on Debug and Release RavenCore, with source lines from `atos` and the Release dSYMs; a relocated, read-only player with an empty environment. The Yes button and a crash under a debugger wait for a hand check.
