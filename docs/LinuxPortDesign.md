# Linux port plan (M4, Linux half)

Status: **a handoff for the Linux contributor** (owner, 2026-12-08: Linux is left to another contributor; the Windows line does no Linux work). Written 2026-12-08 as a proposal; L-A was decided (not before M9's joint review), L-B and L-C were left open (section 6). The contributor may follow this plan or replace it; the delegated choices in section 7 are suggestions to them, not decisions. It is the Linux half of M4 ([ROADMAP.md](../ROADMAP.md#m4--cross-platform-parity)); macOS reached parity on 2026-12-06 ([MacOSBuild.md](MacOSBuild.md)), and this plan follows the same route. Windows stays the head platform (planning decision 21): Linux catches up by implementing the platform areas in [PlatformHandoff.md](PlatformHandoff.md#port-contract-2026-11-27), never by changing shared code, and no Windows milestone waits for it.

## 1. What exists

Checked on the laptop on 2026-12-08, read-only.

**The engine on Linux:**

| Area | Linux today | Missing |
|---|---|---|
| Window | `Linux/XcbWindow.cpp` (537 lines; X11 through XCB) | never run; `Position` and `Borderless` ignored |
| Paths | `Linux/LinuxPaths.cpp` (`/proc/self/exe`) | never run |
| Random | `LinuxRandom.cpp` (`getrandom`, 2026-12-11; built by CI, not yet run on Linux) | `FillRandomBytes`: nothing linked without it |
| Process | `Posix/PosixBuildProcess.cpp`, `Posix/PosixGameModule.cpp` (shared with macOS, verified there) | never run on Linux; capabilities off |
| Files | `Posix/PosixAtomicFile.cpp`; `Fallback/PollDirectoryWatch.cpp` | a native watch (inotify) |
| Input | `Fallback/FallbackKeyNames.cpp` | key names through xkbcommon |
| Diagnostics | `Fallback/FallbackDiagnostics.cpp` (log only) | crash reports |
| Audio | miniaudio, shared | never played on Linux (planning decision 6 is provisional there) |
| Game builds | `cmake/RavenGameModule.cmake` accepts only MSVC on Windows and AppleClang on macOS | GCC/Clang on Linux |
| Player packaging | `cmake/RavenPlayer.cmake` has Windows and macOS branches | a Linux branch |
| CI | `.github/workflows/linux.yml`: compile only, no link, non-blocking (planning decision 4) | link, CPU tests |

**The laptop's WSL:**
- WSL 2.5.7 with Ubuntu 24.04: GCC 13.3 (the same as the Linux CI runner), Clang, CMake 3.28.3. 20 cores, 15 GB of memory and about 950 GB free on the Linux disk.
- WSLg works: `DISPLAY=:0`, a Wayland socket and a PulseAudio server are set, so Linux windows and sound appear on the Windows desktop. XCB windows run through XWayland there, as they do on most current Linux desktops.
- **No GPU Vulkan.** WSL passes the RTX 3070 Ti through for CUDA and Direct3D 12 only (`/usr/lib/wsl/lib` has the NVIDIA CUDA and D3D12 libraries, no Vulkan driver). Mesa 25.2.8's installed Vulkan drivers include **lavapipe**, a software driver that draws on the CPU and offers Vulkan 1.4 with every feature the engine requires (`VulkanPhysicalDevice.cpp:63-76`: timeline semaphores, dynamic rendering, synchronization2, bindless descriptor indexing, multi-draw indirect). Mesa's Vulkan-over-Direct3D-12 driver (Dozen) would use the GPU, but Ubuntu does not ship it, it is experimental, and whether it covers our features is unknown.
- Missing packages: Ninja, the XCB and xkbcommon development packages, `vulkan-tools`, and DXC with `spirv-val` (CI gets them from the LunarG SDK). `sudo` needs the owner's password.

## 2. What WSL can and cannot settle

| WSL settles | Needs a real Linux machine |
|---|---|
| Building and linking with GCC and Clang, CPU tests, a local copy of the Linux CI | Performance numbers (planning decision 19 records them, with no budget gate) |
| Every missing platform area in section 1 | Real GPU drivers: NVIDIA's own, Mesa's AMD and Intel drivers |
| Samples, Arena, the determinism check and the live reload check on lavapipe, with Vulkan validation | A real desktop session, monitors and scaling, audio devices, controllers |
| Sound through WSLg's PulseAudio | A player build on a clean machine |

Lavapipe is slow, so its frame times are never recorded as Linux numbers. It is a correctness driver: it runs the same shaders and synchronization, and validation runs on it.

## 3. Design

**Where the work happens.** A second clone inside WSL's own disk (`~/RavenEngine`), fetching from `D:\RavenEngine` as a git remote. Building on `/mnt/d` crosses Windows file sharing and is several times slower; a Linux-side clone also has Linux line endings and case-sensitive names, which is what players have. Commits made there come back to the Windows checkout through git, never through file copies. Visible runs follow the window rule (announce batches, close every window).

**Toolchain.** The `linux-debug` and `linux-release` presets with Ninja and GCC 13, as CI. Clang is checked once per step for warnings GCC misses. DXC and `spirv-val` come from the LunarG Linux SDK unpacked in the home folder (no `sudo`), the same version CI uses.

**Game modules on Linux.** `Posix/PosixGameModule.cpp` loads with `dlopen`; the game library gets an `$ORIGIN` run path, as macOS uses `@loader_path` (AA2-HR-07). GCC marks some inline statics and template statics as "unique" symbols, which stop `dlclose` from ever unloading a library, so a reloaded game would keep its old copy in memory. Game modules build with `-fno-gnu-unique` and hidden visibility, and the live check proves that a replaced module's old copy is gone (its mapping leaves `/proc/self/maps`).

**Directory watch.** inotify, one watch per folder under the content and source roots, added as folders appear. Events carry file names, so unlike Windows the audit can check only named files; the 2 s full audit stays anyway (owner decision D3 A), because edits through some tools and network folders produce no events. If the watch limit (`max_user_watches`) is reached, the watch logs it once and that root falls back to polling.

**Input.** xkbcommon names keys in the user's layout (`NativeKeyNames`); XKB detectable auto-repeat gives real key-repeat events; focus in and out follow the Windows contract ([InputProcessing.md](InputProcessing.md)). M9's typed text, IME, clipboard and cursor shapes reach Linux when M9 adds those platform areas; X11 IME (XIM or IBus) is its own later step.

**Crash reports.** A signal handler (`SIGSEGV`, `SIGBUS`, `SIGFPE`, `SIGILL`, `SIGABRT`) on its own stack writes `crash.txt` with every thread's stack and the log, into the shared report folder (`Platform/CrashReports.cpp`), like macOS's text report instead of a minidump. Whatever the two share moves to `Platform/Posix/`.

**Native Wayland** is not built now: XCB through XWayland works on every current desktop, including SteamOS's. A Wayland backend is added on a trigger: a blurred window under fractional scaling, or a desktop that drops XWayland.

**Player builds.** A self-contained folder like Windows: the executable, `RavenCore` and the game library with `$ORIGIN` run paths, the content, the license texts, and a start script. Which systems it must run on is decision L-C.

## 4. Steps

Each step is checked on WSL unless marked. Each lands as its own local commit; nothing is pushed without the owner's yes.

| Step | Work | Check |
|---|---|---|
| **L0** | Packages (the owner types the `sudo` password; each download is asked first), the LunarG SDK in the home folder, the WSL-side clone | `linux-debug` and `linux-release` configure |
| **L1** | `Linux/LinuxRandom.cpp` (`getrandom`, partial reads and `EINTR` handled); GCC/Clang branches in `RavenGameModule.cmake` and `RavenGame.cmake` | Debug and Release link with warnings as errors; CPU tests pass; GCC and Clang |
| **L2** | Run on lavapipe | Samples (every scene), Arena and `--determinism-check` run; Vulkan validation clean; the 3D smoke check passes |
| **L3** | Posix build processes and game modules verified, capabilities on; inotify directory watch | The full live check passes on Linux: every reload, rejection and recovery; the old module leaves memory |
| **L4** | xkbcommon key names, key repeat, focus; window `Position` and `Borderless` | Key names in two layouts; rebinding preview; a borderless benchmark window |
| **L5** | Signal-handler crash reports | A forced crash writes a report with every thread's stack and the log |
| **L6** | Audio through miniaudio | Arena's sounds and music play through WSLg; device loss and return |
| **L7** | CI: the Linux job links, runs the CPU tests and the vendored check, Debug and Release | Green on GitHub; it becomes blocking after ten green runs (the rule the `x64-asan` job follows) |
| **L8** | Real Linux (decision L-B): native driver, desktop, packaging (decision L-C) | Samples, Arena and every reload path in Debug and Release; numbers recorded for the Benchmark scenes, the 50k field and the showcases; a player build runs on a clean machine |

**Effort (estimate):** L0–L7 about three working days of sessions, judged from the macOS parity pass (two days with more missing pieces, but on a real machine). L8 about one day once the machine exists.

**Exit (the Linux half of M4):** every sample and every reload path runs in Debug and Release on Linux, the CI job builds and tests, crash reports and audio work, and the real-machine numbers are recorded.

## 5. Risks

- **Lavapipe misses a driver-specific defect.** Real drivers differ in timing and synchronization. L8 on real hardware is the answer; validation on lavapipe catches API misuse first.
- **Real-machine setup (L-B):** a dual-boot partition means resizing the Windows disk, which has only 111 GB free, with Windows 11 device encryption suspended and its recovery key saved first. Linux on an external USB SSD leaves the Windows disk untouched. Either way, Secure Boot may ask for the NVIDIA driver's signing key to be enrolled once. These are steps the owner does at the laptop.
- **glibc and libstdc++ age.** A build on Ubuntu 24.04 needs glibc 2.39 and GCC 13's libstdc++, which older systems lack. Decision L-C fixes which systems count; the player step then picks the build environment (for example Valve's Steam Linux Runtime SDK) that matches.
- **inotify limits** on large content trees: handled by the polling fallback per root.

## 6. Owner decisions

Three decisions; everything else above is delegated (technical, judged by business alignment and expandability) and listed in section 7.

- **L-A — When:** start Linux now in a separate session beside M9, after M9's joint review, or later. **Decided 2026-12-08: after M9's joint review.** Linux then starts with M9's new platform areas (typed text, clipboard, cursor shapes) already in place, so it catches up in one pass; until then the compile-only CI job stays as it is.
- **L-B — Real Linux machine (open):** Linux on an external USB SSD booted on the laptop, a dual-boot partition on the laptop's own disk, a Steam Deck or a similar device, or none for now. The laptop's internal disk (1 TB) has 111 GB free on `C:`; `D:` is the external Samsung T7 holding the repository (exFAT).
- **L-C — Which players (open):** which Linux systems a player build must run on.

## 7. Delegated choices (overrule any)

Work in a WSL-side clone; GCC 13 as the reference compiler with Clang checks; lavapipe as the WSL driver, Dozen not used; XCB only, Wayland on a trigger; `-fno-gnu-unique` and hidden visibility for game modules; inotify with a polling fallback per root; text crash reports like macOS; the CI job blocking after ten green runs.
