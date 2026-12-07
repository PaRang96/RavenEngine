# Publish evaluated target paths for the player build command (scripts/BuildPlayer.py). Content
# selection is independent of the native target and uses the project and scene codecs.
# Lines: platform, tool, the default game, the host and core (with their symbols), the redistributable
# C++ runtime files, every game's module and symbols, and plain copies (the README, licenses, and on macOS the
# Vulkan runtime). Symbols go to the symbols folder beside the package, never into it (docs/ReleaseDesign.md, R2
# and R6): with MSVC each binary's PDB, elsewhere the binary itself, whose debug map the packager turns into a
# dSYM.
set(player_unavailable "")
if(APPLE)
    # A Mac has no Vulkan loader or driver of its own, so the player carries the loader and MoltenVK. The loader
    # finds MoltenVK through vulkan/icd.d beside the executable, which it reads as the main bundle's resources.
    # Both are Apache-2.0, whose text must ship with them; the SDK has none, so it is kept in ThirdParty.
    file(REAL_PATH "${Vulkan_LIBRARY}" player_vulkan_loader)
    get_filename_component(player_vulkan_directory "${player_vulkan_loader}" DIRECTORY)
    find_file(RAVEN_MOLTENVK_DYLIB libMoltenVK.dylib HINTS "${player_vulkan_directory}")
    set(player_vulkan_licenses
        "${PROJECT_SOURCE_DIR}/ThirdParty/VulkanRuntime/Vulkan-Loader-LICENSE.txt"
        "${PROJECT_SOURCE_DIR}/ThirdParty/VulkanRuntime/MoltenVK-LICENSE.txt")
    if(NOT RAVEN_MOLTENVK_DYLIB)
        set(player_unavailable "MoltenVK was not found beside the Vulkan loader (${player_vulkan_directory}).")
    endif()
    foreach(license IN LISTS player_vulkan_licenses)
        if(NOT EXISTS "${license}")
            set(player_unavailable "${license} is missing: see ThirdParty/VulkanRuntime/README.md.")
        endif()
    endforeach()
endif()
if(NOT raven_player_platform OR NOT RAVEN_GAME_ENABLED)
    set(player_inputs "unavailable\tThis preset has no verified player backend with a game module.\n")
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    set(player_inputs "unavailable\tChoose a Release preset for a player folder.\n")
elseif(player_unavailable)
    set(player_inputs "unavailable\t${player_unavailable}\n")
else()
    add_custom_target(RavenPlayerInputs)
    list(TRANSFORM RAVEN_GAMES APPEND "Game" OUTPUT_VARIABLE player_game_targets)
    add_dependencies(RavenPlayerInputs RavenEngine RavenCore RavenSceneTool ${player_game_targets})
    if(MSVC)
        set(player_host_symbols "$<TARGET_PDB_FILE:RavenEngine>")
        set(player_core_symbols "$<TARGET_PDB_FILE:RavenCore>")
        set(player_game_symbols_suffix ".pdb")
    else()
        set(player_host_symbols "$<TARGET_FILE:RavenEngine>")
        set(player_core_symbols "$<TARGET_FILE:RavenCore>")
        set(player_game_symbols_suffix "${CMAKE_SHARED_LIBRARY_SUFFIX}")
    endif()
    string(CONCAT player_inputs
        "platform\t${raven_player_platform}\n"
        "tool\t$<TARGET_FILE:RavenSceneTool>\n"
        "default-game\t${RAVEN_DEFAULT_GAME}\n"
        "host\t$<TARGET_FILE:RavenEngine>\t${player_host_symbols}\n"
        "copy\t$<TARGET_FILE:RavenCore>\t$<TARGET_FILE_NAME:RavenCore>\n"
        "symbol\t${player_core_symbols}\n"
        "copy\t${raven_player_readme}\tREADME.txt\n")
    if(APPLE)
        get_filename_component(player_moltenvk "${RAVEN_MOLTENVK_DYLIB}" REALPATH)
        # The manifest MoltenVK came with names its Vulkan version; the player's copy points at the dylib beside it.
        set(player_icd_api "1.2.0")
        set(player_sdk_icd "${player_vulkan_directory}/../share/vulkan/icd.d/MoltenVK_icd.json")
        if(EXISTS "${player_sdk_icd}")
            file(READ "${player_sdk_icd}" player_sdk_manifest)
            string(JSON player_icd_api ERROR_VARIABLE player_json_error GET "${player_sdk_manifest}" ICD api_version)
            if(player_json_error)
                set(player_icd_api "1.2.0")
            endif()
        endif()
        set(player_icd "${CMAKE_CURRENT_BINARY_DIR}/PlayerVulkan/MoltenVK_icd.json")
        file(WRITE "${player_icd}" "{\n    \"file_format_version\": \"1.0.0\",\n    \"ICD\": {\n"
            "        \"library_path\": \"../../libMoltenVK.dylib\",\n        \"api_version\": \"${player_icd_api}\",\n"
            "        \"is_portability_driver\": true\n    }\n}\n")
        string(APPEND player_inputs
            "copy\t${player_vulkan_loader}\tlibvulkan.1.dylib\n"
            "copy\t${player_moltenvk}\tlibMoltenVK.dylib\n"
            "copy\t${player_icd}\tvulkan/icd.d/MoltenVK_icd.json\n")
        foreach(license IN LISTS player_vulkan_licenses)
            get_filename_component(license_name "${license}" NAME)
            string(APPEND player_inputs "copy\t${license}\tLicenses/${license_name}\n")
        endforeach()
    endif()
    # The C++ runtime of this exact toolset, for profiles that bundle it ("cppRuntime": "bundled",
    # docs/ReleaseDesign.md C8). CMake's module only finds the files here; it installs nothing.
    if(MSVC)
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        include(InstallRequiredSystemLibraries)
        foreach(runtime IN LISTS CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
            string(APPEND player_inputs "runtime\t${runtime}\n")
        endforeach()
    endif()
    foreach(game IN LISTS RAVEN_GAMES)
        string(APPEND player_inputs "game\t${game}\t${RAVEN_GAME_OUTPUT_DIRECTORY}/${game}${CMAKE_SHARED_LIBRARY_SUFFIX}"
            "\t${RAVEN_GAME_OUTPUT_DIRECTORY}/${game}${player_game_symbols_suffix}\n")
    endforeach()
    list(LENGTH RAVEN_PLAYER_SUPPORT_SOURCES player_file_count)
    math(EXPR last_player_file "${player_file_count} - 1")
    foreach(index RANGE ${last_player_file})
        list(GET RAVEN_PLAYER_SUPPORT_SOURCES ${index} source)
        list(GET RAVEN_PLAYER_SUPPORT_DESTINATIONS ${index} destination)
        string(APPEND player_inputs "copy\t${source}\t${destination}\n")
    endforeach()
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PlayerInputs.txt" CONTENT "${player_inputs}")
