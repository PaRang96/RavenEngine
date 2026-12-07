# Shared defaults for the host and independent game-DLL projects.
include_guard(GLOBAL)

# Some CMake versions map C++23 to MSVC's working-draft mode.
# Teach CMake the supported C++23 flag so it emits a single standard option.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND
    CMAKE_CXX23_STANDARD_COMPILE_OPTION MATCHES "c[+][+]latest$")
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-std:c++23" RAVEN_MSVC_HAS_CXX23)
    if(RAVEN_MSVC_HAS_CXX23)
        set(raven_cxx23_option "-std:c++23")
    else()
        check_cxx_compiler_flag("-std:c++23preview" RAVEN_MSVC_HAS_CXX23_PREVIEW)
        if(NOT RAVEN_MSVC_HAS_CXX23_PREVIEW)
            message(FATAL_ERROR "RavenEngine requires MSVC with C++23 support (Visual Studio 2022 17.13 or newer)")
        endif()
        set(raven_cxx23_option "-std:c++23preview")
    endif()
    set(CMAKE_CXX23_STANDARD_COMPILE_OPTION "${raven_cxx23_option}")
    set(CMAKE_CXX23_EXTENSION_COMPILE_OPTION "${raven_cxx23_option}")
    unset(raven_cxx23_option)
endif()

if(APPLE)
    enable_language(OBJCXX)
    # Older CMake releases omit the Objective-C++23 mapping for AppleClang.
    # The same AppleClang release accepts the C++23 flag for both languages.
    if(CMAKE_OBJCXX_COMPILER_ID STREQUAL "AppleClang" AND
        CMAKE_CXX_COMPILER_ID STREQUAL CMAKE_OBJCXX_COMPILER_ID AND
        CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL CMAKE_OBJCXX_COMPILER_VERSION AND
        NOT DEFINED CMAKE_OBJCXX23_STANDARD_COMPILE_OPTION AND
        DEFINED CMAKE_CXX23_STANDARD_COMPILE_OPTION)
        set(CMAKE_OBJCXX23_STANDARD_COMPILE_OPTION "${CMAKE_CXX23_STANDARD_COMPILE_OPTION}")
        set(CMAKE_OBJCXX23_EXTENSION_COMPILE_OPTION "${CMAKE_CXX23_EXTENSION_COMPILE_OPTION}")
    endif()
endif()

# The repository has no C++20 modules. CMake 3.28's policy CMP0155, which the 3.28 floor turns on, would otherwise
# scan every C++23 source for module dependencies: an extra preprocess per edited file (about 0.6-0.7 s of every host
# edit build, CQ2-BLD-01). Turn it back on per target if modules are adopted.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

foreach(raven_language IN ITEMS CXX OBJCXX)
    set(CMAKE_${raven_language}_STANDARD 23)
    set(CMAKE_${raven_language}_STANDARD_REQUIRED ON)
    set(CMAKE_${raven_language}_EXTENSIONS OFF)
endforeach()
unset(raven_language)

# Configurations that write PDB files. Release does too, so a player's crash dump opens with source
# lines from the symbols kept beside each package (docs/ReleaseDesign.md, R2). /OPT:REF and /OPT:ICF
# restore what /DEBUG turns off, so Release code is the same as without debug information.
set(RAVEN_DEBUG_INFO_CONFIGS "Debug,RelWithDebInfo,Release")
if(MSVC)
    add_link_options("$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
else()
    # GCC and Clang: debug information leaves the generated code unchanged. On macOS packaging gathers
    # it into dSYM bundles kept beside the package, the counterpart of the PDBs (docs/PlayerBuild.md).
    add_compile_options("$<$<CONFIG:Release>:-g>")
endif()

# Checking builds (docs/ReleaseDesign.md, R4), each its own preset: x64-asan builds every target with
# AddressSanitizer for the CPU tests, x64-analyze runs MSVC code analysis on Raven's own code.
# Neither is a gate: findings are fixed or recorded, and a false positive never blocks a push.
set(RAVEN_SANITIZE "" CACHE STRING "Sanitizer for every target: empty or address")
set_property(CACHE RAVEN_SANITIZE PROPERTY STRINGS "" address)
option(RAVEN_ANALYZE "Run MSVC code analysis (/analyze) on Raven's own targets" OFF)
# Edit and Continue (/ZI, the engine's Debug default) needs incremental linking, which the sanitizer
# cannot use.
set(RAVEN_EDIT_AND_CONTINUE ON)
if(RAVEN_SANITIZE STREQUAL "address")
    if(MSVC)
        add_compile_options(/fsanitize=address)
        # The runtime checks (/RTC1, in CMake's Debug defaults) cannot be combined with the sanitizer.
        foreach(language IN ITEMS C CXX)
            string(REPLACE "/RTC1" "" CMAKE_${language}_FLAGS_DEBUG "${CMAKE_${language}_FLAGS_DEBUG}")
        endforeach()
        foreach(kind IN ITEMS EXE SHARED MODULE)
            string(REPLACE "/INCREMENTAL" "/INCREMENTAL:NO" CMAKE_${kind}_LINKER_FLAGS_DEBUG "${CMAKE_${kind}_LINKER_FLAGS_DEBUG}")
        endforeach()
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
    set(RAVEN_EDIT_AND_CONTINUE OFF)
elseif(NOT RAVEN_SANITIZE STREQUAL "")
    message(FATAL_ERROR "RAVEN_SANITIZE is empty or address, not '${RAVEN_SANITIZE}'")
endif()

# Every module uses the same dynamic CRT and explicit export annotations.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS OFF)

# One warning level for every project target (planning decision 3, 2026-11-24). Warnings
# fail the build only when RAVEN_WARNINGS_AS_ERRORS is on, which CI sets. Third-party
# targets (RavenFbx) and SYSTEM include directories are excluded.
option(RAVEN_WARNINGS_AS_ERRORS "Treat compiler warnings as errors (set by CI)" OFF)
function(raven_apply_warnings target)
    if(MSVC)
        # C4324: alignas padding is intended on GPU-facing records.
        # Sources are UTF-8; without /utf-8 MSVC reads them in the system code page (Korean on the laptop).
        target_compile_options(${target} PRIVATE /W4 /wd4324 /utf-8 $<$<BOOL:${RAVEN_WARNINGS_AS_ERRORS}>:/WX>)
        # Analysis covers Raven's code; headers included with angle brackets (the standard library,
        # Vulkan, vendored libraries) are left out.
        if(RAVEN_ANALYZE)
            target_compile_options(${target} PRIVATE /analyze /analyze:external- /external:anglebrackets /external:W0)
        endif()
        # getenv is read once on the main thread; the _s variants add nothing here.
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        # Designated initializers that leave fields to their default member initializers are Raven's
        # style for records, which -Wextra's missing-field-initializers flags; MSVC's /W4 has no such warning.
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-missing-field-initializers
            $<$<BOOL:${RAVEN_WARNINGS_AS_ERRORS}>:-Werror>)
    endif()
endfunction()

# Private, stable standard-library headers; project/header edits do not rebuild
# the PCH. Each target owns its artifact because their export definitions differ.
# Extra arguments add target-specific standard headers.
option(RAVEN_USE_PCH "Precompile standard-library headers for engine, sample and game builds" ON)
function(raven_enable_precompiled_headers target)
    if(RAVEN_USE_PCH)
        target_precompile_headers(${target} PRIVATE
            <algorithm> <array> <chrono> <cstdint> <filesystem> <memory>
            <span> <string> <string_view> <unordered_map> <utility> <vector> ${ARGN})
    endif()
endfunction()
