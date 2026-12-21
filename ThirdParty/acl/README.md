# ACL

Unmodified headers from **ACL 2.2.0**, the Animation Compression Library by Nicholas Frechette: the `v2.2.0` tag archive of `https://github.com/nfrechette/acl` (1,660,573 bytes, SHA-256 `a456ec324d887b991796cb2badb54d2dc2dcc04013e106ea025fb27a29b53091`), tag commit `793c534d1b4cd9f6096e97cd050c36fb1a4bae92`, released 2026-12-10. Downloaded on 2026-12-21 with the owner's approval ("Yes, download ACL 2.2.0", docs/SkeletalAnimationDesign.md, AN-C).

**Kept:** `includes/` (182 headers) and `LICENSE`. Each file's git blob ID in `MANIFEST.txt` equals the one in the tag's own tree. The tests, tools, documentation, test data and the `external/` submodules are left out.

**License:** MIT ([LICENSE](LICENSE)), staged as `Licenses/acl-LICENSE.txt` beside the application.

**Needs:** RTM, ACL's math library, 2.4.0 or later (the release notes); the tag's `external/rtm` submodule names RTM's `v2.4.0` commit. RTM 2.4.0 is vendored as `ThirdParty/rtm`; `cmake/RavenAcl.cmake` refuses an older one. The SJSON clip reader and writer under `includes/acl/io` compile only with `ACL_USE_SJSON`, which Raven does not define.

## Rule: never edit these files

Nothing in this folder except this README is changed by hand, so an update is a clean replacement. Its `MANIFEST.txt`, written only by the update script, records every file, and CI checks the copy against it (`scripts/CheckVendored.cmake`). Every Raven setting lives in [`cmake/RavenAcl.cmake`](../../cmake/RavenAcl.cmake):

- **Library:** the header-only `RavenAcl` interface target with `RavenRtm`, a private, system include of RavenCore, with the version pin checked against `includes/acl/version.h`. Only `Private/Animation/CompressedClip.cpp` includes it, so every file that does is built with the same macros, as ACL requires. Game modules and public engine headers never see it, and RavenCore exports none of its symbols.
- **Checks:** `ACL_ON_ASSERT_ABORT` in Debug, which also turns on its allocator's leak and double-free checks; Release keeps ACL's default, no checks.

**Used for:** compressing skeletal clips at load and sampling them (docs/SkeletalAnimationDesign.md, AN-C (c) and A2). Blending, masks, root motion and events are Raven's own.

## Updating to a new release

1. Download the release's tag archive into a new, empty folder outside the repository, with the owner's approval, and extract it.
2. Run `cmake -DSOURCE=<extracted acl-<version>> -P scripts/UpdateAcl.cmake`.
3. Set `RAVEN_ACL_VERSION` in `cmake/RavenAcl.cmake`, update RTM if the release needs a newer one, and record the release, archive hash, tag commit and date above.
4. Read the release's migration notes (`docs/migrating.md` in the archive), then build in Debug and Release and run `ClipCompressionTests`.
