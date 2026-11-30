# Publish evaluated target paths for the player build command (scripts/BuildPlayer.py). Content
# selection is independent of the native target and uses the project and scene codecs.
# Lines: platform, tool, the default game, the host and core (with their PDBs), the redistributable
# C++ runtime files, every game's module and PDB, and plain copies (the README and licenses). PDBs go to the symbols folder beside the
# package, never into it (docs/ReleaseDesign.md, R2 and R6).
if(NOT raven_player_platform OR NOT RAVEN_GAME_ENABLED)
    set(player_inputs "unavailable\tThis preset has no verified player backend with a game module.\n")
elseif(NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    set(player_inputs "unavailable\tChoose a Release preset for a player folder.\n")
else()
    add_custom_target(RavenPlayerInputs)
    list(TRANSFORM RAVEN_GAMES APPEND "Game" OUTPUT_VARIABLE player_game_targets)
    add_dependencies(RavenPlayerInputs RavenEngine RavenCore RavenSceneTool ${player_game_targets})
    string(CONCAT player_inputs
        "platform\t${raven_player_platform}\n"
        "tool\t$<TARGET_FILE:RavenSceneTool>\n"
        "default-game\t${RAVEN_DEFAULT_GAME}\n"
        "host\t$<TARGET_FILE:RavenEngine>\t$<TARGET_PDB_FILE:RavenEngine>\n"
        "copy\t$<TARGET_FILE:RavenCore>\t$<TARGET_FILE_NAME:RavenCore>\n"
        "symbol\t$<TARGET_PDB_FILE:RavenCore>\n"
        "copy\t${raven_player_readme}\tREADME.txt\n")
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
            "\t${RAVEN_GAME_OUTPUT_DIRECTORY}/${game}.pdb\n")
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
