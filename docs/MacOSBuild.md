# Building on macOS

Status as of 2026-12-06: macOS on Apple silicon runs what Windows runs, through the platform interfaces
(planning decision 21): the engine, the Samples and Arena games, game-module, shader, asset and scene reload, crash
reports and relocatable players. Windows stays the head platform; macOS follows it and adds nothing it lacks. The
[verification record](#verification-2026-12-06) below lists what was checked and what was not. Linux is separate
([PlatformHandoff.md](PlatformHandoff.md)).

## Tools

| Tool | Version checked | Notes |
| --- | --- | --- |
| Xcode or its Command Line Tools | Apple clang 21 (Xcode 26) | C++23 and Objective-C++23, with the macOS SDK. |
| CMake, Ninja | CMake 3.28 or newer | Game modules need the Ninja generator, as on Windows. |
| [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#mac) | 1.4.363.0 | The loader, MoltenVK, KosmicKrisp, the validation layer, `dxc` (with `-MF`) and `spirv-val`. Homebrew's `shaderc` has no DXC. |
| Python | 3.10 or newer | The packaging and capture scripts. Xcode's `python3` is 3.9, which is too old. |

## Configure, build, test

`scripts/macos-env.sh` sets up a shell: it sets `SDKROOT` to Xcode's macOS SDK and points the loader at the
validation layer (`$VULKAN_SDK`'s, or Homebrew's `vulkan-validationlayers`). When the loader has no driver of its own,
as with an SDK installed without its system-wide components, it also names the SDK's drivers in `VK_DRIVER_FILES`; a
driver setting you made stays. Source it in each new shell.

```sh
export VULKAN_SDK="$HOME/VulkanSDK/1.4.363.0/macOS"
source scripts/macos-env.sh
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
./out/build/macos-debug/RavenEngine/RavenEngine
./out/build/macos-debug/RavenEngine/RavenEngine --game Arena
```

Release uses `macos-release`. Both build with `-Wall -Wextra` (and `-Werror` under `RAVEN_WARNINGS_AS_ERRORS`);
Release also writes debug information (`-g`), which the player build turns into dSYM bundles. A build tree from
before game modules worked on macOS may still hold `RAVEN_BUILD_GAME_MODULE=OFF`: configure it once with
`--fresh` or `-DRAVEN_BUILD_GAME_MODULE=ON`.

CI ([macos.yml](../.github/workflows/macos.yml)) runs the Windows job's checks on an Apple-silicon runner with
Xcode 26 and Vulkan SDK 1.4.363.0: the vendored and platform-code checks, Debug and Release with
`RAVEN_WARNINGS_AS_ERRORS`, and the CPU tests. The runner has no GPU for the engine, so `gpu` tests run locally.

## Platform backends

The port contract is in [PlatformHandoff.md](PlatformHandoff.md#port-contract-2026-11-27). On macOS every area
has a native backend and every capability is on:

| Area | Files |
| --- | --- |
| Build processes, game modules | `Platform/Posix/PosixBuildProcess.cpp` (`posix_spawn` in its own process group, so cancelling a build ends its tree), `Platform/Posix/PosixGameModule.cpp` (`dlopen`; `ImageContains` through `dladdr`) |
| Directory watch | `Platform/Mac/MacDirectoryWatch.cpp`: one FSEvents stream per watch, a wake-up only, as on Windows |
| Key names | `Platform/Mac/MacKeyNames.cpp`: the active layout's character through `UCKeyTranslate`; `MacKeyCodes.cpp` holds the one key-code table input and names share |
| Window, input | `Platform/Mac/CocoaWindow.mm`, `CocoaInput.mm`: `InputBuffer` with key repeat and focus, Retina content scale, `WindowDesc::Position` and `Borderless` |
| Text input, cursor | `CocoaWindow.mm`'s content view: typed text after each key, the IME through `NSTextInputClient` while a text field has focus, `NSCursor` shapes (below) |
| Clipboard, UI languages | `Platform/Mac/MacClipboard.mm` (`NSPasteboard`), `MacLocale.cpp` (`CFLocaleCopyPreferredLanguages`) |
| Crash reports | `Platform/Mac/MacDiagnostics.cpp` (below) |
| Random bytes, paths | `Platform/Mac/MacRandom.cpp` (`SecRandomCopyBytes`), `MacPaths.cpp` |

Game modules are `<Game>.dylib` with the run paths `@loader_path` and `@executable_path`, so a module finds its
own libraries beside it first, then the host's (AA2-HR-07).

## Vulkan drivers

The SDK installs two Vulkan drivers for Apple GPUs, MoltenVK and KosmicKrisp, and both report the same GPU.
Selection prefers, among GPUs of one kind, the driver whose `maxPerSetDescriptors` holds the 4,098-descriptor
bindless set; with both installed that is KosmicKrisp (Vulkan 1.4, no validation messages). The log names the
driver: `Selected GPU: Apple M1 Pro (MoltenVK 1.4.2)`.

MoltenVK guarantees only 1,212 descriptors per set and answers `vkGetDescriptorSetLayoutSupport` from that figure,
but it creates and runs the bindless set (Metal argument buffers). On MoltenVK the Debug log therefore shows the
validation error `VUID-vkCreateDescriptorSetLayout-support-09582`, and an info line that says this driver is below
the limit; the line does not quote the VUID. The scripts accept this one error on MoltenVK only when the engine
logged that line, and a second report of it or any other message still fails them.

The portability subset's missing features are logged once at startup (B0 contract 8). The engine uses one of them,
`imageViewFormatReinterpretation`: the GI probes' distance atlas is an `R32_UINT` image read through an `R16G16_SFLOAT`
view (`VulkanProbes::CreateAtlas`, since c8e1f55). On MoltenVK the Debug log therefore shows a second validation error,
`VUID-VkImageViewCreateInfo-imageViewFormatReinterpretation-04466`. It is older than the 2026-12-25 work below, which
did not fix it. The scripts do not accept it, so they fail a validated MoltenVK launch when it exits; the engine itself
runs to its end. Its effect on the image a player sees on MoltenVK has not been examined.

Six reference scenes captured on both drivers matched within the renderer's image tolerance.

To try one driver, name its manifest: `VK_DRIVER_FILES="$VULKAN_SDK/share/vulkan/icd.d/MoltenVK_icd.json"`.

## Crash reports

`MacDiagnostics.cpp` implements R2 ([ReleaseDesign.md](ReleaseDesign.md)) as `Win32Diagnostics.cpp` does, with
macOS means:
- Processor faults (bad memory access, stack overflow on any thread, illegal and trap instructions) reach a Mach
  exception port that a writer thread receives on, so nothing runs on the crashed thread's stack. `std::abort`,
  which every `std::terminate` reaches (uncaught exceptions, exceptions leaving a thread or a `noexcept` function,
  pure virtual calls, a failed `RAVEN_ASSERT`), is caught by a SIGABRT handler that hands the thread to the
  writer. A terminate hook names the exception that nothing caught.
- Each report is `<user data>/Crashes/<UTC time>/` (ten kept, `Platform/CrashReports.cpp` shared with Windows) with
  `crash.txt` and the run's log. macOS has no minidump: `crash.txt` holds every thread's stack, the loaded
  images with their load addresses and UUIDs, and the crash line. Frames below the innermost point inside their
  call, so `atos -o <binary or .dSYM> -l <load address> <address>` prints the calling source line.
- Players see the same message as on Windows (C3) as a system alert; Yes shows the report in Finder
  (`open -R`). The process then ends with `128 + signal` and no system crash dialog. A watchdog ends it after
  60 s if the writer stalls.
- With a debugger attached at install, faults go to the debugger. `BreakIntoDebugger` checks `P_TRACED`.

## Text input and the cursor

M9's text input follows Windows (docs/EditorDesign.md, F3). Every key is recorded as a key first, then what it types
joins `InputState::Typed`, as `WM_CHAR` follows `WM_KEYDOWN`; keys without a `Key` value still type. Control
characters and the private-use characters AppKit gives function and arrow keys are dropped, and Command or Control
chords type nothing. While no text field has focus the view has no input context, so game keys never open a
composition; `SetTextInput` activates it and the IME's `setMarkedText:` becomes `InputState::Composition` (its
selected range is the target, as Japanese clauses use it; Hangul selects nothing). `firstRectForCharacterRange:`
returns the caret's rectangle, so the candidates open beside it. `CancelComposition` and focus loss discard the
IME's copy. Cursor shapes come from a cursor-update tracking area; macOS has no four-way arrow, so `Move` is the
open hand, and an inactive application cannot change the pointer.

Editing shortcuts follow macOS: Command for select all, copy, cut, paste, undo and redo, and Option for word moves in
text (`PlatformCapabilities::CommandKeyShortcuts`, [EditorDesign.md](EditorDesign.md#f5--commands-keys-and-settings-2026-12-10-built-on-macos)).
The developer keys keep Control. The engine's keys are saved in `~/Library/Application Support/RavenEngine/`.

## Players

`scripts/BuildPlayer.py --preset macos-release --profile <profile>` packages `out/player/macos-arm64/<profile>/`
([PlayerBuild.md](PlayerBuild.md)). A Mac has no Vulkan runtime, so the folder carries the SDK's loader
(`libvulkan.1.dylib`) and MoltenVK (`libMoltenVK.dylib`) with `vulkan/icd.d/MoltenVK_icd.json`. The loader finds
that manifest beside the executable, which it reads as the main bundle's resources, so the player sets no
environment. The packager replaces the build's run paths with `@loader_path`, signs the changed images ad hoc
(or with `--sign-command`), checks that every library loads from macOS or the package, and writes dSYM bundles to
`<profile>.symbols/`. The loader's and MoltenVK's Apache-2.0 texts must be in `ThirdParty/VulkanRuntime/` first
([README](../ThirdParty/VulkanRuntime/README.md)); without them the player build stops and names the file.
The player README is `docs/MacPlayerReadme.txt`.

## Test scripts

The smoke, live-reload and benchmark scripts run on Windows and macOS with the same cases (ARCH-PLAT-04).
`scripts/RavenHost.py` holds every OS difference: presets, file names, the window driver, displays, process CPU
time and the frame trace's clock. On macOS it builds `scripts/MacTestDriver.m` into `out/test-driver/` and loads
it into the engine with `DYLD_INSERT_LIBRARIES`; the driver finds the engine window and sends it keys, clicks,
drags, held modifiers, resizes and the close request on its main thread, and reports the display scale, as Windows posts window messages, so it needs no
accessibility permission. Renamed on 2026-12-07 (older records use the old names): `Test-Windows3D.ps1` is now
`Test-Smoke3D.py`, `Test-Windows3DLive.py` is `Test-Live3D.py`, `Benchmark-Windows3D.py` is `Benchmark3D.py`,
`Windows3DSmoke.cpp` is `Smoke3D.cpp`, and `Windows3DHighRefresh.py` moved into `RavenHost.py` and `Benchmark3D.py`.

```sh
python3 scripts/Test-Smoke3D.py macos-debug
python3 scripts/Test-Live3D.py macos-release
python3 scripts/Benchmark3D.py measure current
python3 scripts/Test-Editor.py
```

- The live check passes through the Materials and Sponza scenes, which need the glTF test models
  (`scripts/FetchTestModels.py --tool out/build/macos-debug/RavenEngine/RavenSceneTool`); it stops at the start
  without them.
- KosmicKrisp has no `fillModeNonSolid`, so it has no wireframe view; the engine logs that and F7 skips it.
  `Benchmark3D.py --view wireframe` needs MoltenVK.
- Native-resolution runs (`showcase`, `scale`) need an awake display; `caffeinate -d` keeps it awake for a run.

## Verification (2026-12-06)

MacBook Pro, Apple M1 Pro, macOS 26.5.1, Apple clang 21, Vulkan SDK 1.4.363.0.

- **Builds and tests:** Debug and Release build warning-free with `-Werror`; `ctest` passes 9 of 9 in both (the
  CPU tests and the GPU test). `scripts/CheckPlatformCode.cmake` passes. Release `PhysicsTests` aborted
  intermittently with "pure virtual function called" until `JoltJobs` waited for its queued jobs on destruction;
  50 runs then passed.
- **Game modules:** Samples and Arena build as dylibs exporting only `RavenGetGameContract` and
  `RavenRegisterSystems`. Generation 1 activates in about 400 ms. Editing `Games/Samples/Source/Rotators.cpp`
  activated generation 2 (837 ms after the change was seen), and reverting it generation 3.
- **Reload (M5 platform exit):** with the Collection scene running in Debug, `Cull.comp.hlsl` reloaded (compile
  40 ms, pipelines 32 ms) and reloaded again when restored; `Color.vert.hlsl` reloaded (compile 48 ms, pipelines
  229 ms); a `numthreads` change was rejected with "numthreads is (32, 1, 1); the engine dispatches (64, 1, 1)"
  and the running shader kept; a texture reloaded both ways; a malformed scene was refused while the world kept
  running, and the restored file reloaded (import 0.1 ms, publish 2.0 ms). A comment-only shader edit compiles to
  the same code and correctly publishes nothing.
- **Directory watch:** a probe of the FSEvents backend passed its 10 checks in each of three runs. FSEvents may
  report a change made just before the stream started; the reload service treats any wake-up as a hint only.
- **Games (M6 platform exit):** Samples and Arena run in Debug and Release; the six reference scenes, including
  Benchmark-500, render on MoltenVK and KosmicKrisp.
- **Input and window:** key names follow the layout (ABC: A, Q, Z, 1, -, ;, `, §, and numpad 5 as "5"; AZERTY maps
  the physical Q key to "A"); keys that print nothing fall back to English names; other threads get the cached
  name. A probe window showed the default placement centered (640 x 360 points, a 1280 x 720 framebuffer at scale
  2), a positioned window at exactly (120, 80), and a borderless one at level 25 (above the menu bar) with no frame.
  The host with `--borderless 120 80 800 500` made a 1600 x 1000 swapchain.
- **Crash reports:** a probe linked to Debug and to Release RavenCore wrote a report for an access violation on the
  main thread and on a worker, an uncaught exception, `std::abort`, an exception leaving a thread and a `noexcept`
  function, a pure virtual call, a stack overflow on the main thread and on a worker, a trap instruction and a
  failed `RAVEN_ASSERT`. Each named its cause, for example `Crash: bad memory access writing address 0x0
  (EXC_BAD_ACCESS, SIGSEGV) at probe-release+0x109C` and `C++ exception that nothing caught (std::runtime_error:
  nothing caught this)`. `atos` with the dSYMs printed `probe.cpp:80` for the asserting line and `Log.cpp:236`
  inside `FailAssertion`. Twelve crashes in one folder left ten reports. The player message was shown (the writer
  waited in `CFUserNotificationDisplayAlert`).
- **Player:** the `public-preview` package, copied to a read-only folder whose path has spaces and started with an
  empty environment (no Vulkan SDK variables), selected its bundled MoltenVK, read its own content, wrote to
  `~/Library/Application Support/RavenEngine/Samples` and presented frames. The license texts were added on
  2026-12-07 and the package rebuilt with them.

### Frame times (2026-12-07)

Planning decision 19 asks macOS to run the samples at interactive rates and record the numbers, with no budget.
Every measured scene runs at 54 FPS or more. Same machine, on AC power, built-in 120 Hz display, Release
`RavenEngine --no-watch --scene <id>`, `RAVEN_FRAME_TRACE`, the default 1280 x 720 drawable (640 x 360 points at
scale 2), FIFO, default quality. As in [Benchmark3D.md](Benchmark3D.md): 1.5 s warmup after the scene first
draws, 4 s capture, three runs per case with the middle one in reverse order, nearest-rank percentiles, median
of the three. The benchmark scenes are animated. Overlook and Hall are measured at 1280 x 720 rather than
at native resolution. The host has no quit key, so a test-only library closed the window on SIGTERM, as the Windows
driver posts `WM_CLOSE`.

| Driver | Scene | FPS | Frame interval p50 / p95 (ms) | CPU preparation p50 / p95 (ms) | GPU p50 / p95 (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| KosmicKrisp | Benchmark-100 | 120.0 | 8.34 / 9.08 | 1.35 / 1.80 | 5.65 / 6.58 |
| KosmicKrisp | Benchmark-500 | 120.0 | 8.33 / 9.08 | 1.50 / 1.90 | 5.50 / 6.44 |
| KosmicKrisp | Benchmark-2000 | 120.0 | 8.34 / 9.07 | 1.66 / 2.13 | 5.64 / 6.42 |
| KosmicKrisp | Benchmark-4000 | 120.0 | 8.33 / 8.55 | 0.59 / 0.75 | 6.84 / 6.99 |
| KosmicKrisp | Overlook | 69.5 | 16.63 / 17.59 | 0.35 / 0.44 | 14.05 / 14.12 |
| KosmicKrisp | Hall | 54.8 | 16.67 / 25.31 | 0.24 / 0.34 | 17.93 / 17.99 |
| MoltenVK | Benchmark-100 | 120.0 | 8.32 / 8.90 | 8.25 / 8.82 | 5.77 / 7.17 |
| MoltenVK | Benchmark-500 | 120.0 | 8.33 / 8.86 | 8.24 / 8.77 | 5.64 / 6.97 |
| MoltenVK | Benchmark-2000 | 119.8 | 8.33 / 8.78 | 8.25 / 8.69 | 6.09 / 7.31 |
| MoltenVK | Benchmark-4000 | 120.0 | 8.33 / 8.67 | 8.25 / 8.60 | 6.22 / 7.20 |
| MoltenVK | Overlook | 93.4 | 8.33 / 17.64 | 5.44 / 9.63 | 10.62 / 11.03 |
| MoltenVK | Hall | 68.3 | 16.69 / 17.59 | 5.85 / 9.62 | 14.61 / 14.68 |

- **CPU preparation** is frame work minus the fence, acquire and present waits, as on Windows. KosmicKrisp waits
  for the display in image acquisition (about 6.6 ms of the 8.3 ms frame at 2,000 meshes), so its figure is the
  engine's own work. MoltenVK waits inside submission instead (`record_submit_ns` about 7.1 ms), so its figure
  includes that wait; the engine's own stages (gameplay, scene gather, renderer preparation) are about 1 ms
  on either driver.
- **GPU:** the benchmark scenes are bound by the 120 Hz display on both drivers. The lit showcases are GPU-bound.
  MoltenVK is faster there (Overlook 11.0 vs 14.1 ms, Hall 14.7 vs 18.0 ms p95), and KosmicKrisp is selected by
  default only because it holds the bindless set within its reported limits (see Vulkan drivers). The draw-call
  column reads 4 and 2 because meshes are drawn indirectly.
- Each run logged one "Fixed step dropped" warning while the scene loaded, and none during capture.

### Apple M4 Pro (2026-12-25)

At 3840 x 2160 the lit showcases ran at 41 to 51 FPS on this machine. With the automatic render scale
([VisualQualityDesign.md](VisualQualityDesign.md)) they hold the display's 60 Hz on both drivers. As above, the numbers
are recorded with no budget (planning decision 19).

MacBook Pro, Apple M4 Pro with 16 GPU cores, macOS 27.0, Apple clang 21, Vulkan SDK 1.4.363.0, on AC power, lid closed,
one external 3840 x 2160 display reported as 60 Hz. Release, FIFO, high quality, TAA. `Benchmark3D.py showcase` fills the
display with Overlook and Hall, and `measure` runs the benchmark scenes in a 1280 x 720 drawable. Both warm up for 1.5 s
after the scene loads and capture 4 s, three runs per case, with nearest-rank percentiles; the tables give the median of
the three. After the change, the KosmicKrisp showcase used the engine's own choice with both drivers visible; the other
runs named their driver in `VK_DRIVER_FILES`.

Before (origin/master at 3878405, every pixel rendered):

| Driver | Scene | FPS | Frame interval p50 / p95 (ms) | GPU p50 / p95 (ms) |
| --- | --- | ---: | ---: | ---: |
| KosmicKrisp | Overlook | 50.7 | 16.70 / 33.50 | not valid |
| KosmicKrisp | Hall | 42.9 | 16.76 / 33.58 | not valid |
| MoltenVK | Overlook | 51.2 | 16.70 / 33.45 | 19.54 / 20.01 |
| MoltenVK | Hall | 40.6 | 16.92 / 33.51 | 24.65 / 25.07 |

The cost of pixels, also at 3878405, with a smaller drawable. One run per cell, except the first row, which repeats the
medians above:

| Drawable | KosmicKrisp FPS, Overlook / Hall | MoltenVK FPS, Overlook / Hall | MoltenVK GPU p50 (ms), Overlook / Hall |
| --- | ---: | ---: | ---: |
| 3840 x 2160 | 50.7 / 42.9 | 51.2 / 40.6 | 19.5 / 24.6 |
| 3200 x 1800 | 60.0 / 57.7 | 59.7 / 59.8 | 13.9 / 14.8 |
| 2880 x 1620 | 60.0 / 59.8 | 60.0 / 60.0 | 14.1 / 14.4 |
| 2560 x 1440 | 60.0 / 60.0 | 60.0 / 60.0 | 13.8 / 14.0 |
| 2240 x 1260 | 60.0 / 60.0 | 60.0 / 60.0 | 13.9 / 13.8 |
| 1920 x 1080 | 60.0 / 60.0 | 60.0 / 60.0 | 13.8 / 13.2 |

After, with the default settings. The showcases fill 3840 x 2160; the benchmark scenes are the animated ones without
file watching:

| Driver | Scene | Render size | FPS | Frame interval p50 / p95 (ms) | CPU preparation p50 / p95 (ms) | GPU p50 / p95 (ms) |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| KosmicKrisp | Overlook | 2560 x 1440 | 60.0 | 16.66 / 17.51 | 1.37 / 1.91 | 14.16 / 14.85 |
| KosmicKrisp | Hall | 2560 x 1440 | 60.0 | 16.67 / 17.67 | 1.00 / 1.80 | 14.03 / 14.78 |
| KosmicKrisp | Benchmark-100 | 1280 x 720 | 111.0 | 8.24 / 9.46 | 0.52 / 0.75 | 3.87 / 7.50 |
| KosmicKrisp | Benchmark-500 | 1280 x 720 | 96.3 | 8.38 / 25.35 | 0.69 / 1.12 | 5.14 / 9.68 |
| KosmicKrisp | Benchmark-2000 | 1280 x 720 | 103.0 | 8.38 / 25.27 | 0.79 / 1.24 | 6.25 / 8.38 |
| MoltenVK | Overlook | 2560 x 1440 | 60.0 | 16.66 / 17.35 | 16.60 / 17.27 | 14.57 / 15.16 |
| MoltenVK | Hall | 2560 x 1440 | 60.0 | 16.66 / 17.36 | 16.60 / 17.28 | 14.31 / 15.14 |
| MoltenVK | Benchmark-100 | 1280 x 720 | 119.9 | 8.32 / 9.26 | 8.29 / 9.23 | 2.78 / 6.53 |
| MoltenVK | Benchmark-500 | 1280 x 720 | 119.6 | 8.39 / 9.25 | 8.34 / 9.16 | 5.36 / 7.98 |
| MoltenVK | Benchmark-2000 | 1280 x 720 | 119.7 | 8.35 / 9.20 | 8.31 / 9.14 | 5.82 / 7.61 |

- **What was M1-only was the measurement.** Every Apple silicon Mac runs these drivers on the same Metal stack, and the
  engine chooses between MoltenVK and KosmicKrisp the same way on each (see Vulkan drivers).
- **The showcase rows are the automatic scale's start.** The capture begins about 1.5 s after the scene loads, before the
  scale first tries a larger size. Where it settles comes from separate runs of Hall, 150 s each, judged over the 30 s
  after the first failed trial. KosmicKrisp held 2880 x 1620 and missed 0.11% to 0.17% of refreshes in five of five runs.
  MoltenVK held 3200 x 1800 and missed 0.12% to 0.67% in seven of eight, and is marginal there: in some runs that size
  later missed over 1% and the scale stepped down. In the eighth the GPU slowed down for some seconds, for a reason that
  was not found, the scale stepped down inside the judged window, and 1.3% were missed.
- **Frame interval p95.** No showcase run after the change has an interval above 25 ms (about 240 intervals a run, the
  longest 22.5 ms); the runs before it have 30 to 88 each. The p95 still missed the 17.5 ms set for this measurement on
  KosmicKrisp, by 0.01 ms in Overlook and 0.17 ms in Hall. It shows when the driver's blocking wait returns, which varies
  by about a millisecond around the refresh: origin/master's 60 FPS runs with smaller drawables read 16.7 to 17.8 ms.
- **GPU time stops falling once the frame fits the refresh interval.** On MoltenVK it stays near 14 ms from 3200 x 1800
  down to 1920 x 1080, so it does not show how much room is left.
- **GPU times on KosmicKrisp.** At origin/master they were not valid (1.5e15 ms). Each timestamp query is now reset just
  before it is written, so every render graph pass is timed on both drivers. A pass without a time is NaN in the frame
  trace and a dash in the timing panel. MoltenVK's GPU times before the change were taken with the script's check for
  missing timestamps relaxed, because some frames had none.
- **The 1280 x 720 window is not held to 60 Hz.** With FIFO on the same display, the 12 `measure` cases ran at 119 to
  120 FPS on MoltenVK and 83 to 115 FPS on KosmicKrisp, where eight of the 12 have a p95 near 25 ms. Before the change
  nearly every run stayed at 60 FPS, but three on MoltenVK ran at 120. The change does not cause it: later the
  same day origin/master's executable, in a 1280 x 720 drawable resized as `measure` does, ran at the same 8.4 ms
  interval, 119.8 and 119.7 FPS on MoltenVK and 86.4 and 85.5 on KosmicKrisp, beside 119.8 and 119.8, and 81.9 and
  74.0, with the change (Benchmark-2000, the last 4 s of each run). The system paced that window at 120 Hz although the
  display's mode reads 60 Hz; why was not investigated. So these rows are not a before and after comparison.
- **Not verified:** M1, M2, M3 and M5 hardware with the automatic scale, the built-in ProMotion panel, and Windows with a
  fixed scale below 1.
- **The live check.** With the glTF test models fetched, `Test-Live3D.py` passes on KosmicKrisp. On MoltenVK it stops
  at its first validated launch on the second validation error named under Vulkan drivers, and on no other; its parts
  that run without the validation layer pass there.
- **Two columns read differently on the two drivers.** MoltenVK waits for the refresh inside record and submit, which
  the benchmark counts as CPU preparation, so that column is near 16.6 ms in its showcase rows; KosmicKrisp waits in
  image acquisition, which is not counted. A single pass's GPU time is not comparable between the drivers either: in
  Hall MoltenVK reports about 0.003 ms for the Probe light pass where KosmicKrisp reports 0.4 ms.
- **Found and not fixed:** the frame-rate cap's sleep runs over (`--max-fps 30` gives 28.6 FPS and `--max-fps 60` about
  54.8), and `Benchmark3D.py` rejects an impossible GPU time for the frame but not for a single pass.

### Test scripts (2026-12-07)

- `Test-Smoke3D.py` passed in Debug and Release: the edited game module built from a copied game root, a failed
  build kept it, and `Raven3DSmoke` ran under validation.
- `Test-Live3D.py` passed in Debug and Release with the test models fetched: every reload and rejection case,
  the validated TAA and SMAA graphs, and in Release the layer-free pass, six idle samples (3.1 ms of process CPU
  per frame, frame p95 9.1-9.3 ms at 120 Hz) and the relocated `--no-watch` launch. Layer-free save to visible:
  shaders 300-430 ms, compute 158 ms, PNG 133 ms, FBX 175 ms, materials 181-418 ms, scene recovery 151 ms; game
  rule 1.95 s to activation (build 1.4 s).
- **Fixed: game-module activation stalled one frame for about 375 ms** (M5's limit is 100 ms on every reload path,
  met on Windows at 61 ms or less). The reload trace put it all in `load`: macOS spends about 180 ms on the first
  `dlopen` of any new file, even one byte-identical to a file it already loaded, and every activation loads a fresh
  execution copy. The build worker now copies and loads the module before the handoff
  ([EngineModules.md](EngineModules.md#reload-scope)). Rerun: the load (373-377 ms) runs on the build thread,
  the frame thread spends 0-1 ms, and the longest frame during a game-rule reload is 9.3 ms (Debug: 9.2 ms, from
  382.6 ms); both live checks pass in full. Startup and F5 still
  load on the main thread (about 210 ms at startup).
- `Benchmark3D.py`: `validate` (2,000 meshes, Debug, validation and screenshots), `measure` (12 cases, frame
  p95 9.5-10.2 ms at 120 Hz), `reload` (save to present 933 ms) and `showcase` (3456 x 2234 borderless, Overlook
  41.5 FPS, Hall 27.5 FPS on KosmicKrisp) passed.
- Found on the way: the loader splits `VK_INSTANCE_LAYERS` at `:` outside Windows, so the live check's
  screenshot-and-validation list now joins with the OS separator; and the frame trace's clock is not Python's
  `perf_counter` on macOS (`RavenHost.trace_clock_ns`).

### M9 platform areas (2026-12-10)

- Windows' M9 push (`cd19e3d..e1a89a7`) builds in Debug and Release; CPU tests 11/11 and the GPU test pass in both,
  and the live check passes in both. `DataFormatsTests` had failed: macOS's libc++ matches a `catch` by the address
  of the type's information, so `DataError` and `DataFileError` are now `RAVEN_EXCEPTION`
  ([PlatformHandoff.md](PlatformHandoff.md#macos-status-2026-12-06)).
- **Clipboard and languages:** a probe set and read Korean, Arabic, Japanese and symbols through `NSPasteboard`
  both ways (checked against `pbcopy` and `pbpaste`); the languages were the system's (`ko-KR`) and followed
  `-AppleLanguages`.
- **The widget test screen** (`--ui-probe`, Debug, validation on), driven through a probe copy of
  `MacTestDriver.m` with typing, Control chords and a simulated IME: typed text (`Helloé1`), Ctrl+A and Ctrl+C
  to the system clipboard, Ctrl+V of Korean from it, a composition shown in place with only the open syllable
  underlined (`한그`), and a click into another field keeping `한그` with the IME's copy dropped. With the engine
  active, the pointer was the I-beam over a field and the arrow over the scene. No validation message.
- **Not checked:** typing through a real IME (needs a person at the Mac with the Korean input source, as Windows
  checked it), and the Japanese and Chinese IMEs' target ranges, which Windows did not check either.
- **The smoke test** does not link on any platform since M9: `GameSession.cpp`, which it compiles itself, now needs
  the private string tables and reload service.

### Hand checks (2026-12-07)

- **Unicode paths:** the `public-preview` player, copied to a read-only folder named with Korean, Japanese,
  accented letters, an emoji and spaces, and started with an empty environment from `/`, read its content from
  there, activated its module and presented frames.
- **Minimize and restore** (Debug, KosmicKrisp, validation on), through a probe copy of `MacTestDriver.m` with
  `miniaturize:` and `deminiaturize:`, as Windows checked it with posted messages: the size stayed 2560 x 1440,
  frames ran undrawn at 26 per second while minimized (the 30 per second throttle), the first restored frames
  presented and the rate returned to 120 per second; no validation message, no "fixed step dropped" warning, exit
  code 0. One frame took about 580 ms on entering minimize and one on restore, while AppKit ran the window
  animation; nothing is drawn then. Resizing is in every live check.
- **A physical non-US keyboard** is not checked on Windows either ([InputProcessing.md](InputProcessing.md));
  the layout-name check above covers AZERTY.

Checked on Windows on 2026-12-08, after the merge: the renamed scripts (`Test-Live3D.py`, `Test-Smoke3D.py`) pass in
Debug and Release on the test laptop, and Windows reloads go through the build worker's load: 86–210 ms on the build
thread, 0–1 ms on the frame thread, no validation message.

Not checked yet:
- A crash under an attached debugger: the probe writes its report without one (exit code 139), but `lldb` waits
  on macOS's Developer Tools Access prompt, which needs the owner's password.
- The player message's buttons (Yes showing Finder); Windows records only that its message appeared.
- The hardened runtime and notarization: both need the publisher's Developer ID ([PlayerBuild.md](PlayerBuild.md#sign-a-release)).
- Audio is heard: the device opens (`Core Audio ... 48000 Hz, 2 channels`) and the engine mixes, but nobody
  listened. Windows captured it through endpoint loopback; macOS needs a permission prompt for that or a listener.
