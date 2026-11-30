# Replaces ThirdParty/cgltf with the files of a cgltf release (ThirdParty/cgltf/README.md). The copy
# is never edited by hand; every Raven setting lives in cmake/RavenCgltf.cmake, so an update is this
# script plus the version pin there.
#
#   cmake -DSOURCE=<folder holding cgltf.h and LICENSE> -P scripts/UpdateCgltf.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<folder holding cgltf.h and LICENSE>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_files cgltf.h LICENSE)
foreach(path IN LISTS kept_files)
    if(NOT EXISTS "${source}/${path}")
        message(FATAL_ERROR "${source} is not a cgltf download: ${path} is missing")
    endif()
endforeach()

file(STRINGS "${source}/cgltf.h" line LIMIT_COUNT 1 REGEX "^ \\* Version: [0-9.]+")
if(NOT line MATCHES "Version: ([0-9]+\\.[0-9]+)")
    message(FATAL_ERROR "Cannot read the version from ${source}/cgltf.h")
endif()
set(version "${CMAKE_MATCH_1}")

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(cgltf "${source}" VERSION ${version} ${kept_files})
message(STATUS "Next: set RAVEN_CGLTF_VERSION to ${version} in cmake/RavenCgltf.cmake and record the release in ThirdParty/cgltf/README.md")
