# Select native engine sources and dependencies for the current platform.
if(WIN32)
    set(raven_native_directory "Windows")
    target_compile_definitions(RavenCore PRIVATE UNICODE _UNICODE)
    target_link_libraries(RavenCore PRIVATE user32 imm32 bcrypt ole32 shell32 dbghelp)
    if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        set(raven_player_platform "windows-x64")
        set(raven_player_readme "${PROJECT_SOURCE_DIR}/docs/WindowsPlayerReadme.txt")
    endif()
elseif(APPLE)
    set(raven_native_directory "Mac")
    # Players are packaged where they have been checked: Apple silicon.
    if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64" AND (NOT CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"))
        set(raven_player_platform "macos-arm64")
        set(raven_player_readme "${PROJECT_SOURCE_DIR}/docs/MacPlayerReadme.txt")
    endif()
    target_compile_options(RavenCore PRIVATE
        $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
    )
    find_library(COCOA_LIBRARY Cocoa REQUIRED)
    find_library(QUARTZCORE_LIBRARY QuartzCore REQUIRED)
    # SecRandomCopyBytes for Platform::FillRandomBytes (Mac/MacRandom.cpp).
    find_library(SECURITY_LIBRARY Security REQUIRED)
    # FSEvents for Platform::DirectoryWatch (Mac/MacDirectoryWatch.cpp).
    find_library(CORESERVICES_LIBRARY CoreServices REQUIRED)
    # Text Input Sources and UCKeyTranslate for Platform::GetNativeKeyName (Mac/MacKeyNames.cpp).
    find_library(CARBON_LIBRARY Carbon REQUIRED)
    target_compile_definitions(RavenCore PRIVATE _UNICODE)
    set(raven_platform_fallbacks)
    # Shared POSIX files a Mac backend replaces: the UI languages come from the system's list, not the locale
    # variables macOS does not set for applications.
    set(raven_posix_replaced PosixLocale)
    target_link_libraries(RavenCore PRIVATE ${COCOA_LIBRARY} ${QUARTZCORE_LIBRARY} ${SECURITY_LIBRARY}
        ${CORESERVICES_LIBRARY} ${CARBON_LIBRARY})

    # The loader opens the validation layer dynamically; Homebrew's manifest
    # names only the dylib, so Debug builds need its directory in the runpath.
    find_library(RAVEN_VULKAN_VALIDATION_LIBRARY
        NAMES VkLayer_khronos_validation
        HINTS "$ENV{VULKAN_SDK}/lib" "${Vulkan_INCLUDE_DIR}/../lib"
    )
    if(RAVEN_VULKAN_VALIDATION_LIBRARY)
        get_filename_component(RAVEN_VULKAN_VALIDATION_LIBRARY_DIRECTORY
            "${RAVEN_VULKAN_VALIDATION_LIBRARY}" DIRECTORY)
        set_property(TARGET RavenCore RavenEngine APPEND PROPERTY BUILD_RPATH
            "$<$<CONFIG:Debug>:${RAVEN_VULKAN_VALIDATION_LIBRARY_DIRECTORY}>"
        )
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    find_package(Threads REQUIRED)
    pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb xcb-xkb xkbcommon xkbcommon-x11)
    pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
    pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
    pkg_get_variable(WAYLAND_PROTOCOLS_DATA_DIR wayland-protocols pkgdatadir)
    find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
    set(raven_wayland_protocol_dir "${WAYLAND_PROTOCOLS_DATA_DIR}/stable/xdg-shell")
    set(raven_wayland_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/wayland")
    file(MAKE_DIRECTORY "${raven_wayland_generated_dir}")
    add_custom_command(
        OUTPUT
            "${raven_wayland_generated_dir}/xdg-shell-client-protocol.h"
            "${raven_wayland_generated_dir}/xdg-shell-protocol.c"
        COMMAND "${WAYLAND_SCANNER}" client-header
            "${raven_wayland_protocol_dir}/xdg-shell.xml"
            "${raven_wayland_generated_dir}/xdg-shell-client-protocol.h"
        COMMAND "${WAYLAND_SCANNER}" private-code
            "${raven_wayland_protocol_dir}/xdg-shell.xml"
            "${raven_wayland_generated_dir}/xdg-shell-protocol.c"
        DEPENDS "${raven_wayland_protocol_dir}/xdg-shell.xml"
        VERBATIM
    )
    target_sources(RavenCore PRIVATE
        "${raven_wayland_generated_dir}/xdg-shell-protocol.c")
    set_source_files_properties(
        "${raven_wayland_generated_dir}/xdg-shell-protocol.c"
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    target_include_directories(RavenCore PRIVATE "${raven_wayland_generated_dir}")
    set(raven_native_directory "Linux")
    # Linux text reports unwind frame records from the stopped threads' registers.
    target_compile_options(RavenCore PRIVATE -fno-omit-frame-pointer)
    target_compile_options(RavenEngine PRIVATE -fno-omit-frame-pointer)
    # Linux replaces the polling directory-watch fallback with its inotify backend.
    set(raven_platform_fallbacks FallbackClipboard)
    target_link_libraries(RavenCore PRIVATE
        PkgConfig::XCB PkgConfig::WAYLAND ${CMAKE_DL_LIBS} Threads::Threads)
else()
    message(FATAL_ERROR "A window backend is not implemented for this platform yet")
endif()

# The platform folders this OS builds (docs/PlatformLayerDesign.md): its own, and shared POSIX
# code off Windows, less the POSIX files its own backend replaces. Then one fallback per area the OS has no backend for yet, listed in its branch
# above; a backend that lands removes its entry and sets its capability.
set(raven_platform_folders "${raven_native_directory}")
if(NOT WIN32)
    list(APPEND raven_platform_folders Posix)
endif()
foreach(folder IN LISTS raven_platform_folders)
    set(raven_folder_sources "${raven_private_files}")
    list(FILTER raven_folder_sources INCLUDE REGEX "/Private/Platform/${folder}/.*\\.(cpp|hpp|mm)$")
    if(folder STREQUAL "Posix")
        foreach(replaced IN LISTS raven_posix_replaced)
            list(FILTER raven_folder_sources EXCLUDE REGEX "/Posix/${replaced}\\.cpp$")
        endforeach()
    endif()
    target_sources(RavenCore PRIVATE ${raven_folder_sources})
endforeach()
# Windows.h's settings for the Windows backend, the only code that includes it: no min/max macros and no
# rarely used APIs (sockets, RPC, DDE). Set here once instead of before each include.
if(WIN32)
    set(raven_windows_sources "${raven_private_files}")
    list(FILTER raven_windows_sources INCLUDE REGEX "/Private/Platform/Windows/.*\\.cpp$")
    set_property(SOURCE ${raven_windows_sources} TARGET_DIRECTORY RavenCore APPEND PROPERTY COMPILE_DEFINITIONS
        WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
foreach(fallback IN LISTS raven_platform_fallbacks)
    target_sources(RavenCore PRIVATE "Private/Platform/Fallback/${fallback}.cpp")
endforeach()
# Platform/<OS>/PlatformCapabilitiesOs.hpp, included by Platform/PlatformCapabilities.hpp.
target_include_directories(RavenCore PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Private/Platform/${raven_native_directory}")
