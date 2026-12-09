# yyjson 0.13.0: the JSON reader and writer behind Raven's own JSON classes (docs/DataFormats.md, DF-2).
#
# ThirdParty/yyjson is an unmodified upstream copy, replaced only by scripts/UpdateYyjson.cmake. Every
# Raven setting lives in this file. Only the JSON classes under Private/ include it; games and public
# headers see Raven's value tree, never yyjson.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/RavenThirdParty.cmake")

set(RAVEN_YYJSON_VERSION 0.13.0)
set(RAVEN_YYJSON_ROOT "${PROJECT_SOURCE_DIR}/ThirdParty/yyjson")

# Builds RavenYyjson.
function(raven_add_yyjson)
    file(STRINGS "${RAVEN_YYJSON_ROOT}/src/yyjson.h" line LIMIT_COUNT 1 REGEX "^#define YYJSON_VERSION_STRING")
    if(NOT line MATCHES "\"([0-9]+\.[0-9]+\.[0-9]+)\"")
        message(FATAL_ERROR "Cannot read the version from ThirdParty/yyjson/src/yyjson.h")
    endif()
    raven_check_version(yyjson ${RAVEN_YYJSON_VERSION} "${CMAKE_MATCH_1}")
    add_library(RavenYyjson STATIC "${RAVEN_YYJSON_ROOT}/src/yyjson.c")
    set_source_files_properties("${RAVEN_YYJSON_ROOT}/src/yyjson.c" PROPERTIES LANGUAGE C)
    raven_third_party(RavenYyjson)
    target_include_directories(RavenYyjson SYSTEM PUBLIC "${RAVEN_YYJSON_ROOT}/src")
    # Files go through Raven (UTF-8 paths, Raven's errors), so yyjson's own file functions are compiled out.
    # Must match between the library and its users, hence PUBLIC.
    target_compile_definitions(RavenYyjson PUBLIC YYJSON_DISABLE_FILE=1)
endfunction()
