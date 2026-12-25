# meshoptimizer 1.3: the simplifier behind Private/Assets/MeshLods.cpp, which makes every imported mesh's
# simpler LODs (docs/CrowdsDesign.md, CR2; owner approval 2026-12-25).
#
# ThirdParty/meshoptimizer is an unmodified upstream copy, replaced only by scripts/UpdateMeshoptimizer.cmake.
# Every Raven setting lives in this file; only MeshLods.cpp includes it.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_MESHOPTIMIZER_VERSION 1.3)
set(RAVEN_MESHOPTIMIZER_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer")

# Models are imported in Debug builds too, where an unoptimized simplifier would hold up every load.
option(RAVEN_MESHOPTIMIZER_OPTIMIZE_DEBUG "Compile meshoptimizer with optimization in Debug builds" ON)

# Builds RavenMeshoptimizer.
function(raven_add_meshoptimizer)
    file(STRINGS "${RAVEN_MESHOPTIMIZER_ROOT}/src/meshoptimizer.h" line LIMIT_COUNT 1
        REGEX "^#define MESHOPTIMIZER_VERSION [0-9]+")
    if(NOT line MATCHES "MESHOPTIMIZER_VERSION [0-9]+ /\\* ([0-9.]+) \\*/")
        message(FATAL_ERROR "Cannot read MESHOPTIMIZER_VERSION from ThirdParty/meshoptimizer/src/meshoptimizer.h")
    endif()
    raven_check_version(meshoptimizer ${RAVEN_MESHOPTIMIZER_VERSION} "${CMAKE_MATCH_1}")
    # Local to this function, so they reach the library's directory only, as RAVEN_JOLT_OPTIMIZE_DEBUG does.
    if(RAVEN_MESHOPTIMIZER_OPTIMIZE_DEBUG AND MSVC)
        set(CMAKE_CXX_FLAGS_DEBUG "/O2 /Ob2")
    elseif(RAVEN_MESHOPTIMIZER_OPTIMIZE_DEBUG)
        set(CMAKE_CXX_FLAGS_DEBUG "-O2")
    endif()
    add_subdirectory("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/RavenMeshoptimizer" "${CMAKE_BINARY_DIR}/ThirdParty/meshoptimizer")
endfunction()
