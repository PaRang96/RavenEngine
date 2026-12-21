# Replaces ThirdParty/rtm with the headers of an RTM release (ThirdParty/rtm/README.md). The copy is
# never edited by hand; every Raven setting lives in cmake/RavenRtm.cmake, so an update is this script
# plus the version pin there. ACL (ThirdParty/acl) names the RTM version it needs.
#
#   cmake -DSOURCE=<the extracted v<version> tag archive of github.com/nfrechette/rtm> -P scripts/UpdateRtm.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<the extracted RTM release>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_paths includes LICENSE)
if(NOT EXISTS "${source}/includes/rtm/version.h")
    message(FATAL_ERROR "${source} is not an RTM release: includes/rtm/version.h is missing")
endif()

set(parts "")
foreach(part MAJOR MINOR PATCH)
    file(STRINGS "${source}/includes/rtm/version.h" line REGEX "^#define RTM_VERSION_${part} [0-9]+$")
    if(NOT line MATCHES " ([0-9]+)$")
        message(FATAL_ERROR "Cannot read RTM_VERSION_${part} from ${source}/includes/rtm/version.h")
    endif()
    list(APPEND parts "${CMAKE_MATCH_1}")
endforeach()
list(JOIN parts "." version)

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(rtm "${source}" VERSION ${version} ${kept_paths})
message(STATUS "Next: set RAVEN_RTM_VERSION to ${version} in cmake/RavenRtm.cmake and record the release in "
    "ThirdParty/rtm/README.md")
