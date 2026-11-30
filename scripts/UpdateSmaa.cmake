# Replaces ThirdParty/smaa with the files of the SMAA reference implementation (ThirdParty/smaa/README.md).
# The copy is never edited by hand; every Raven setting lives in cmake/RavenSmaa.cmake and in Raven's own
# shaders that include SMAA.hlsl, so an update is this script plus the commit pin there.
#
#   cmake -DSOURCE=<folder holding SMAA.hlsl, LICENSE.txt and Textures/> -DCOMMIT=<commit> -P scripts/UpdateSmaa.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE OR NOT DEFINED COMMIT)
    message(FATAL_ERROR "Pass -DSOURCE=<folder holding SMAA.hlsl, LICENSE.txt and Textures/> and -DCOMMIT=<commit>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_files SMAA.hlsl LICENSE.txt Textures/AreaTex.h Textures/SearchTex.h)
foreach(path IN LISTS kept_files)
    if(NOT EXISTS "${source}/${path}")
        message(FATAL_ERROR "${source} is not an SMAA download: ${path} is missing")
    endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(smaa "${source}" VERSION ${COMMIT} ${kept_files})
message(STATUS "Next: set RAVEN_SMAA_COMMIT to ${COMMIT} in cmake/RavenSmaa.cmake and record the files in ThirdParty/smaa/README.md")
