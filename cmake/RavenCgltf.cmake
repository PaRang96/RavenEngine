# cgltf 1.15: the glTF 2.0 reader behind Private/Assets/GltfModel.cpp (docs/VisualQualityDesign.md, V-E).
#
# ThirdParty/cgltf is an unmodified upstream copy, replaced only by scripts/UpdateCgltf.cmake. Every Raven
# setting lives in this file and in GltfModel.cpp's one implementation block; only GltfModel.cpp includes it.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_CGLTF_VERSION 1.15)
set(RAVEN_CGLTF_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/cgltf")

# Builds the header-only RavenCgltf interface target.
function(raven_add_cgltf)
    file(STRINGS "${RAVEN_CGLTF_ROOT}/cgltf.h" line LIMIT_COUNT 1 REGEX "^ \\* Version: [0-9.]+")
    if(NOT line MATCHES "Version: ([0-9]+\\.[0-9]+)")
        message(FATAL_ERROR "Cannot read the version from ThirdParty/cgltf/cgltf.h")
    endif()
    raven_check_version(cgltf ${RAVEN_CGLTF_VERSION} "${CMAKE_MATCH_1}")
    add_library(RavenCgltf INTERFACE)
    target_include_directories(RavenCgltf SYSTEM INTERFACE "${RAVEN_CGLTF_ROOT}")
    # Stored meshes name the reader that made them (Private/Assets/MeshImport.cpp), so a new release makes them again.
    target_compile_definitions(RavenCgltf INTERFACE RAVEN_CGLTF_VERSION_TEXT="${RAVEN_CGLTF_VERSION}")
endfunction()
