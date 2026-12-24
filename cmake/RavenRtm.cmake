# RTM 2.4.0 (Realtime Math): the SIMD math library ACL is written on (docs/SkeletalAnimationDesign.md, AN-C).
#
# ThirdParty/rtm is an unmodified upstream copy, replaced only by scripts/UpdateRtm.cmake. Every Raven setting
# lives in this file. Only the animation code under Private/Animation includes it, through RavenAcl.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_RTM_VERSION 2.4.0)
set(RAVEN_RTM_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/rtm")

# The version the copy's own header states.
function(raven_read_rtm_version out)
    set(parts "")
    foreach(part MAJOR MINOR PATCH)
        file(STRINGS "${RAVEN_RTM_ROOT}/includes/rtm/version.h" line REGEX "^#define RTM_VERSION_${part} [0-9]+$")
        if(NOT line MATCHES " ([0-9]+)$")
            message(FATAL_ERROR "Cannot read RTM_VERSION_${part} from ThirdParty/rtm/includes/rtm/version.h")
        endif()
        list(APPEND parts "${CMAKE_MATCH_1}")
    endforeach()
    list(JOIN parts "." version)
    set(${out} "${version}" PARENT_SCOPE)
endfunction()

# Builds the header-only RavenRtm interface target. RTM picks its SIMD code from the compiler's own flags:
# NEON on arm64, SSE2 on x86-64, the player CPU floor (ROADMAP planning decision 11), so nothing is set here.
function(raven_add_rtm)
    raven_read_rtm_version(version)
    raven_check_version(RTM ${RAVEN_RTM_VERSION} "${version}")
    add_library(RavenRtm INTERFACE)
    target_include_directories(RavenRtm SYSTEM INTERFACE "${RAVEN_RTM_ROOT}/includes")
    # Development builds stop at a broken RTM precondition; players keep RTM's default, no checks.
    target_compile_definitions(RavenRtm INTERFACE $<$<CONFIG:Debug>:RTM_ON_ASSERT_ABORT>)
endfunction()
