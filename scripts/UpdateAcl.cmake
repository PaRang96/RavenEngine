# Replaces ThirdParty/acl with the headers of an ACL release (ThirdParty/acl/README.md). The copy is
# never edited by hand; every Raven setting lives in cmake/RavenAcl.cmake, so an update is this script
# plus the version pin there. ACL needs RTM (ThirdParty/rtm), at the version its release names.
#
#   cmake -DSOURCE=<the extracted v<version> tag archive of github.com/nfrechette/acl> -P scripts/UpdateAcl.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED SOURCE)
    message(FATAL_ERROR "Pass -DSOURCE=<the extracted ACL release>")
endif()
file(REAL_PATH "${SOURCE}" source)

set(kept_paths includes LICENSE)
if(NOT EXISTS "${source}/includes/acl/version.h")
    message(FATAL_ERROR "${source} is not an ACL release: includes/acl/version.h is missing")
endif()

set(parts "")
foreach(part MAJOR MINOR PATCH)
    file(STRINGS "${source}/includes/acl/version.h" line REGEX "^#define ACL_VERSION_${part} [0-9]+$")
    if(NOT line MATCHES " ([0-9]+)$")
        message(FATAL_ERROR "Cannot read ACL_VERSION_${part} from ${source}/includes/acl/version.h")
    endif()
    list(APPEND parts "${CMAKE_MATCH_1}")
endforeach()
list(JOIN parts "." version)

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
raven_vendor_copy(acl "${source}" VERSION ${version} ${kept_paths})
message(STATUS "Next: set RAVEN_ACL_VERSION to ${version} in cmake/RavenAcl.cmake, check the RTM version the "
    "release needs, and record the release in ThirdParty/acl/README.md")
