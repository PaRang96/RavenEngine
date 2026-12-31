# Replaces ThirdParty/MikkTSpace with the files of a MikkTSpace commit (ThirdParty/MikkTSpace/README.md).
# The copy is never edited by hand; every Raven setting lives in cmake/RavenMikkTSpace.cmake. MikkTSpace
# has no releases, so the commit is recorded in the README instead of a version.
#
#   cmake -DSOURCE=<folder holding mikktspace.c and mikktspace.h> -P scripts/UpdateMikkTSpace.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<folder holding mikktspace.c and mikktspace.h>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_files mikktspace.c mikktspace.h)
foreach(path IN LISTS kept_files)
    if(NOT EXISTS "${source}/${path}")
        message(FATAL_ERROR "${source} is not a MikkTSpace download: ${path} is missing")
    endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(MikkTSpace "${source}" ${kept_files})
message(STATUS "Next: record the commit and hashes in ThirdParty/MikkTSpace/README.md, and bump ImporterVersion::Fbx in RavenEngine/Private/Core/ImporterVersions.hpp so stored meshes are made again")
