# Builds one game root's module against the completed engine (docs/DataModelDesign.md, FD-17).
# Each Games/<Name>/CMakeLists.txt calls raven_add_game(<Name>) from a standalone child project
# that RavenEngine configures; the game sees only RavenEngine/Public.
if(NOT RAVEN_ROOT OR NOT RAVEN_CORE_LIBRARY OR NOT RAVEN_GAME_OUTPUT)
    message(FATAL_ERROR "Configure game modules through RavenEngine")
endif()
include("${RAVEN_ROOT}/cmake/RavenBuildSettings.cmake")
include("${RAVEN_ROOT}/cmake/RavenGameSources.cmake")
include("${RAVEN_ROOT}/cmake/GameContract.cmake")

function(raven_add_game name)
    raven_game_contract("${RAVEN_ROOT}" contract)
    raven_game_sources("${CMAKE_CURRENT_SOURCE_DIR}" sources headers)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/GameContract.hpp" CONTENT
        "#pragma once\nnamespace Raven::GameBuild { inline constexpr char Contract[] = \"${contract}\"; }\n")
    add_library(${name} SHARED ${sources} ${headers})
    target_include_directories(${name} PRIVATE "${RAVEN_ROOT}/RavenEngine/Public" "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    # A file imported from the completed engine build: rebuilding this project never relinks RavenCore.
    target_link_libraries(${name} PRIVATE "${RAVEN_CORE_LIBRARY}")
    target_compile_definitions(${name} PRIVATE RAVEN_GAME_EXPORTS)
    # A content-derived command key also detects edits with equal/coarse timestamps.
    foreach(source IN LISTS sources)
        file(SHA256 "${source}" source_digest)
        string(SHA256 build_digest "${contract}|${source}|${source_digest}")
        set_property(SOURCE "${source}" APPEND PROPERTY
            COMPILE_DEFINITIONS "RAVEN_GAME_BUILD_ID=${build_digest}")
    endforeach()
    raven_apply_warnings(${name})
    # Only RavenRegisterSystems and RavenGetGameContract leave the module (docs/EngineModules.md,
    # module contract): no inline static of a game binds to another image (AA2-HR-02). No effect on Windows.
    set_target_properties(${name} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    if(MSVC)
        # Debug info, so breakpoints bind in game code. /Zi rather than /ZI: the module is replaced by
        # reloading, not by Edit and Continue.
        set_property(TARGET ${name} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:${RAVEN_DEBUG_INFO_CONFIGS}>:ProgramDatabase>")
    endif()
    if(APPLE)
        # The host loads <Name><ModuleSuffix> (GameBuildConfig.hpp), so no "lib" prefix. Its dependencies
        # resolve from the module's folder, then the application folder, as the Windows loader searches
        # (AA2-HR-07); the run path is the same in the build tree and in players, so no build-tree path
        # is written into the module.
        set_target_properties(${name} PROPERTIES PREFIX ""
            BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@loader_path;@executable_path" INSTALL_NAME_DIR "@rpath")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # The host loads <Name><ModuleSuffix> beside RavenCore. Resolve the engine library from the
        # module's own directory in both the build tree and a player package.
        set_target_properties(${name} PROPERTIES PREFIX "" BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
        target_compile_options(${name} PRIVATE -fno-omit-frame-pointer)
        # libstdc++ gives some inline definitions default visibility; if RavenCore binds to those
        # copies in this image, the dynamic loader keeps the module mapped after dlclose.
        set(exports "${CMAKE_CURRENT_BINARY_DIR}/RavenGameLinux.map")
        file(WRITE "${exports}" "{ global: RavenGetGameContract; RavenRegisterSystems; local: *; };\n")
        target_link_options(${name} PRIVATE "LINKER:--version-script,${exports}")
        set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${exports}")
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${name} PRIVATE -fno-gnu-unique)
        endif()
    endif()
    # <format> dominates a one-file game edit; this PCH cut its compile from 1.75 to 1.0 s
    # (docs/HotReloadDesign.md, H5). Since M6C the game-facing engine headers (systems, input
    # mapping, UI, sound, physics) cost a one-file edit more than <format> did, so they are
    # precompiled too; they change only with a host rebuild (docs/GameServicesDesign.md, C10).
    file(GLOB game_component_headers RELATIVE "${RAVEN_ROOT}/RavenEngine/Public"
        "${RAVEN_ROOT}/RavenEngine/Public/Raven/Components/*.hpp")
    list(TRANSFORM game_component_headers PREPEND "<")
    list(TRANSFORM game_component_headers APPEND ">")
    raven_enable_precompiled_headers(${name} <cmath> <exception> <format> <numbers>
        <Raven/Core/GameSystems.hpp> <Raven/Core/Log.hpp> <Raven/Scene/SceneCommands.hpp>
        ${game_component_headers})
    # A DLL is a runtime output on Windows; a shared library is a library output elsewhere.
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${RAVEN_GAME_OUTPUT}"
        LIBRARY_OUTPUT_DIRECTORY "${RAVEN_GAME_OUTPUT}")

    # Expected runtime artifacts are derived from the target, not registered by hand.
    if(MSVC)
        # Linker PDB files are not removed by Ninja's ordinary clean rule.
        set(pdb "$<TARGET_PDB_FILE:${name}>")
        set_property(TARGET ${name} APPEND PROPERTY ADDITIONAL_CLEAN_FILES "${pdb}")
        # The configurations in RAVEN_DEBUG_INFO_CONFIGS produce a linker PDB.
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/GameOutputs.txt" CONTENT
            "$<TARGET_FILE:${name}>\n$<$<CONFIG:${RAVEN_DEBUG_INFO_CONFIGS}>:${pdb}\n>")
    else()
        # Clang keeps debug information in the objects, which a debugger finds through the module's debug
        # map; packaging gathers it into a dSYM beside the package (docs/PlayerBuild.md).
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/GameOutputs.txt" CONTENT "$<TARGET_FILE:${name}>\n")
    endif()
endfunction()
