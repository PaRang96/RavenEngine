# SMAA, the reference implementation by Jimenez et al.: the player's alternative to temporal anti-aliasing
# (docs/VisualQualityDesign.md, V-C and T18).
#
# ThirdParty/smaa is an unmodified upstream copy, replaced only by scripts/UpdateSmaa.cmake. Every Raven
# setting lives in this file, in Raven's shaders that include SMAA.hlsl (Renderer/Shaders/Smaa.hlsli defines
# its porting macros) and in VulkanSmaaTextures.cpp, the only file that includes the texture headers.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_SMAA_COMMIT 71c806a838bdd7d517df19192a20f0c61b3ca29d)
set(RAVEN_SMAA_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/smaa")

# Builds the header-only RavenSmaa interface target: the precomputed area and search textures.
function(raven_add_smaa)
    file(STRINGS "${RAVEN_SMAA_ROOT}/MANIFEST.txt" line REGEX "^version ")
    if(NOT line STREQUAL "version ${RAVEN_SMAA_COMMIT}")
        message(FATAL_ERROR "ThirdParty holds SMAA ${line}, not commit ${RAVEN_SMAA_COMMIT}. Update it with "
            "scripts/UpdateSmaa.cmake and keep RAVEN_SMAA_COMMIT in step (ThirdParty/smaa/README.md).")
    endif()
    add_library(RavenSmaa INTERFACE)
    target_include_directories(RavenSmaa SYSTEM INTERFACE "${RAVEN_SMAA_ROOT}")
endfunction()
