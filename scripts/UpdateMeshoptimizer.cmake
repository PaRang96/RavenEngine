# Replaces ThirdParty/meshoptimizer with the library part of an extracted meshoptimizer release
# (ThirdParty/meshoptimizer/README.md). The copy is never edited by hand; every Raven setting lives in
# cmake/RavenMeshoptimizer.cmake, so an update is this script plus the version pin there.
#
#   cmake -DSOURCE=<extracted meshoptimizer-x.y folder> -P scripts/UpdateMeshoptimizer.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<extracted meshoptimizer release folder>")
endif()
if(NOT EXISTS "${SOURCE}/src/meshoptimizer.h")
    message(FATAL_ERROR "${SOURCE} is not a meshoptimizer release: src/meshoptimizer.h is missing")
endif()
file(STRINGS "${SOURCE}/src/meshoptimizer.h" line LIMIT_COUNT 1 REGEX "^#define MESHOPTIMIZER_VERSION [0-9]+")
if(NOT line MATCHES "MESHOPTIMIZER_VERSION [0-9]+ /\\* ([0-9.]+) \\*/")
    message(FATAL_ERROR "Cannot read the version from ${SOURCE}/src/meshoptimizer.h")
endif()
set(version "${CMAKE_MATCH_1}")

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(meshoptimizer "${SOURCE}" VERSION ${version} src LICENSE.md)
message(STATUS "Next: set RAVEN_MESHOPTIMIZER_VERSION to ${version} in cmake/RavenMeshoptimizer.cmake and record the release in ThirdParty/meshoptimizer/README.md")
