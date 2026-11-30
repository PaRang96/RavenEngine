# MikkTSpace: the tangent generator behind Private/Assets/MeshTangents.cpp (docs/VisualQualityDesign.md, T7).
# Normal maps baked in Blender, Substance and most tools assume its tangents, so a mesh without them gets
# exactly these.
#
# ThirdParty/MikkTSpace is an unmodified upstream copy of commit 3e895b49d05e, replaced only by
# scripts/UpdateMikkTSpace.cmake. Every Raven setting lives in this file; only MeshTangents.cpp includes it.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_MIKKTSPACE_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/MikkTSpace")

# Builds RavenMikkTSpace.
function(raven_add_mikktspace)
    add_library(RavenMikkTSpace STATIC "${RAVEN_MIKKTSPACE_ROOT}/mikktspace.c")
    set_source_files_properties("${RAVEN_MIKKTSPACE_ROOT}/mikktspace.c" PROPERTIES LANGUAGE C)
    raven_third_party(RavenMikkTSpace)
    target_include_directories(RavenMikkTSpace SYSTEM PUBLIC "${RAVEN_MIKKTSPACE_ROOT}")
    if(UNIX)
        target_link_libraries(RavenMikkTSpace PRIVATE m)
    endif()
endfunction()
