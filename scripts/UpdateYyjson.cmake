# Replaces ThirdParty/yyjson with the files of a yyjson release (ThirdParty/yyjson/README.md). The copy
# is never edited by hand; every Raven setting lives in cmake/RavenYyjson.cmake, so an update is this
# script plus the version pin there.
#
#   cmake -DSOURCE=<extracted release, holding src/yyjson.c> -P scripts/UpdateYyjson.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<extracted release, holding src/yyjson.c>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_files src/yyjson.c src/yyjson.h LICENSE)
foreach(path IN LISTS kept_files)
    if(NOT EXISTS "${source}/${path}")
        message(FATAL_ERROR "${source} is not a yyjson release: ${path} is missing")
    endif()
endforeach()

file(STRINGS "${source}/src/yyjson.h" line LIMIT_COUNT 1 REGEX "^#define YYJSON_VERSION_STRING")
if(NOT line MATCHES "\"([0-9]+\.[0-9]+\.[0-9]+)\"")
    message(FATAL_ERROR "Cannot read the version from ${source}/src/yyjson.h")
endif()
set(version "${CMAKE_MATCH_1}")

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(yyjson "${source}" VERSION ${version} ${kept_files})
message(STATUS "Next: set RAVEN_YYJSON_VERSION to ${version} in cmake/RavenYyjson.cmake and record the release in ThirdParty/yyjson/README.md")
