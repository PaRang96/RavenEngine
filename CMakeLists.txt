# One floor for every machine and CI (ROADMAP planning decision 20): it fixes CMake's policies, so a
# newer CMake builds Raven exactly as 3.28 does. 3.28 is what Ubuntu 24.04 LTS ships.
cmake_minimum_required(VERSION 3.28)

project(RavenEngine VERSION 0.1.0 LANGUAGES C CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/RavenBuildSettings.cmake")

# Edit and Continue debug information for MSVC Debug (policy CMP0141, which the 3.28 floor sets), and
# plain program databases otherwise, Release included (RAVEN_DEBUG_INFO_CONFIGS) and in sanitizer builds.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
    "$<$<CONFIG:${RAVEN_DEBUG_INFO_CONFIGS}>:$<IF:$<AND:$<BOOL:${RAVEN_EDIT_AND_CONTINUE}>,$<CXX_COMPILER_ID:MSVC>,$<CONFIG:Debug,RelWithDebInfo>>,EditAndContinue,ProgramDatabase>>"
)

# Useful for clang-based tooling when using a compatible generator such as Ninja.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED)

add_subdirectory(RavenEngine)

# Tracked CTest suites. GPU-dependent tests carry the "gpu" label so CI can
# run CPU tests on machines without a Vulkan device (ctest -LE gpu).
# Source snapshots used by benchmark and smoke scripts may omit Tests/.
option(RAVEN_BUILD_TESTS "Build the RavenEngine CTest suites" ON)
if(RAVEN_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/CMakeLists.txt")
    enable_testing()
    add_subdirectory(Tests)
endif()
