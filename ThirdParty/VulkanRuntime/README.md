# Vulkan runtime licenses (macOS players)

A macOS player carries the Vulkan loader (`libvulkan.1.dylib`) and MoltenVK (`libMoltenVK.dylib`) from the
Vulkan SDK it was built with (`cmake/RavenPlayer.cmake`), because a Mac has no Vulkan runtime of its own. Both
are Apache-2.0, which requires their license text to ship with them, and the SDK does not include it. The
player build copies these two files into the package's `Licenses/` folder and refuses to package without them:

| File | Source |
| --- | --- |
| `Vulkan-Loader-LICENSE.txt` | `LICENSE.txt` of https://github.com/KhronosGroup/Vulkan-Loader |
| `MoltenVK-LICENSE.txt` | `LICENSE` of https://github.com/KhronosGroup/MoltenVK |

The SDK's `VERSIONS.txt` names the commit of each that it was built from. When a new SDK changes either
license, replace both with `cmake -DLOADER=<Vulkan-Loader checkout> -DMOLTENVK=<MoltenVK checkout> -P
scripts/UpdateVulkanRuntime.cmake`, which copies them unmodified under these names and writes `MANIFEST.txt`
for `scripts/CheckVendored.cmake`.
