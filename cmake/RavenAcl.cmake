# ACL 2.2.0, the Animation Compression Library: clip compression and sampling for skeletal animation
# (docs/SkeletalAnimationDesign.md, AN-C (c)). Blending, masks, root motion and events are Raven's own.
#
# ThirdParty/acl is an unmodified upstream copy, replaced only by scripts/UpdateAcl.cmake. Every Raven setting
# lives in this file. Only Private/Animation/CompressedClip.cpp includes ACL; game modules and public headers
# never see it, so every file that includes it is built with the same macros, as ACL requires.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/RavenRtm.cmake")

set(RAVEN_ACL_VERSION 2.2.0)
# The oldest RTM this ACL builds with (its release notes); ACL's headers do not check it themselves.
set(RAVEN_ACL_NEEDS_RTM 2.4.0)
set(RAVEN_ACL_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/acl")

# Builds the header-only RavenAcl interface target, with RavenRtm.
function(raven_add_acl)
    set(parts "")
    foreach(part MAJOR MINOR PATCH)
        file(STRINGS "${RAVEN_ACL_ROOT}/includes/acl/version.h" line REGEX "^#define ACL_VERSION_${part} [0-9]+$")
        if(NOT line MATCHES " ([0-9]+)$")
            message(FATAL_ERROR "Cannot read ACL_VERSION_${part} from ThirdParty/acl/includes/acl/version.h")
        endif()
        list(APPEND parts "${CMAKE_MATCH_1}")
    endforeach()
    list(JOIN parts "." version)
    raven_check_version(ACL ${RAVEN_ACL_VERSION} "${version}")
    if(RAVEN_RTM_VERSION VERSION_LESS RAVEN_ACL_NEEDS_RTM)
        message(FATAL_ERROR "ACL ${RAVEN_ACL_VERSION} needs RTM ${RAVEN_ACL_NEEDS_RTM} or later; ThirdParty holds RTM "
            "${RAVEN_RTM_VERSION}. Update it with scripts/UpdateRtm.cmake (ThirdParty/rtm/README.md).")
    endif()
    if(NOT TARGET RavenRtm)
        raven_add_rtm()
    endif()
    add_library(RavenAcl INTERFACE)
    target_include_directories(RavenAcl SYSTEM INTERFACE "${RAVEN_ACL_ROOT}/includes")
    target_link_libraries(RavenAcl INTERFACE RavenRtm)
    # Development builds stop at a broken ACL precondition, which also turns on its allocator's leak and
    # double-free checks; players keep ACL's default, no checks. The SJSON clip files (ACL_USE_SJSON) stay off.
    target_compile_definitions(RavenAcl INTERFACE $<$<CONFIG:Debug>:ACL_ON_ASSERT_ABORT>)
endfunction()
