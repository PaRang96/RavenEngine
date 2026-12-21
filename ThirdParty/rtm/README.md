# RTM

Unmodified headers from **RTM 2.4.0** (Realtime Math) by Nicholas Frechette: the `v2.4.0` tag archive of `https://github.com/nfrechette/rtm` (420,536 bytes, SHA-256 `f3fe8bfe4457db9f55605921919f7c8f5d90674ed9b9b42a8c3bf02123d4d7d8`), tag commit `d333385e302686529fc2e981e8ba64249554040d`, released 2026-11-01. Downloaded on 2026-12-21 with the owner's approval ("Yes, download RTM 2.4.0", docs/SkeletalAnimationDesign.md, AN-C).

**Kept:** `includes/` (77 headers) and `LICENSE`. Each file's git blob ID in `MANIFEST.txt` equals the one in the tag's own tree. The tests, tools, documentation and the `external/` submodules are left out.

**License:** MIT ([LICENSE](LICENSE)), staged as `Licenses/rtm-LICENSE.txt` beside the application.

**Why it is here:** ACL (`ThirdParty/acl`) is written on RTM: its headers include RTM's, and its interface reads and writes RTM's quaternions and vectors. ACL 2.2.0 needs RTM 2.4.0 or later, and its tag pins exactly this commit.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenRtm.cmake`](../../cmake/RavenRtm.cmake):

- **Library:** the header-only `RavenRtm` interface target, reached only through `RavenAcl`, a private, system include of RavenCore. Game modules and public engine headers never see it.
- **SIMD:** RTM picks its code from the compiler's own flags: NEON on arm64 and SSE2 on x86-64, the player CPU floor (ROADMAP planning decision 11). Raven sets none.
- **Checks:** `RTM_ON_ASSERT_ABORT` in Debug; Release keeps RTM's default, no checks.

## Updating to a new release

1. Download the release's tag archive into a new, empty folder outside the repository, with the owner's approval, and extract it.
2. Run `cmake -DSOURCE=<extracted rtm-<version>> -P scripts/UpdateRtm.cmake`.
3. Set `RAVEN_RTM_VERSION` in `cmake/RavenRtm.cmake` and record the release, archive hash, tag commit and date above. ACL's version must accept it (`RAVEN_ACL_NEEDS_RTM` in `cmake/RavenAcl.cmake`).
4. Build in Debug and Release and run `ClipCompressionTests`.
