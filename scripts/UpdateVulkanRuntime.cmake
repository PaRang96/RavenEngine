# Replaces ThirdParty/VulkanRuntime with the license texts of the Vulkan loader and MoltenVK, which macOS
# players carry (ThirdParty/VulkanRuntime/README.md). The copies are never edited by hand; each upstream
# file only takes the name the player's Licenses/ folder uses. Run it when a new Vulkan SDK changes
# either license; the SDK's VERSIONS.txt names the commits it was built from.
#
#   cmake -DLOADER=<Vulkan-Loader checkout> -DMOLTENVK=<MoltenVK checkout> -P scripts/UpdateVulkanRuntime.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED LOADER OR NOT DEFINED MOLTENVK)
    message(FATAL_ERROR "Pass -DLOADER=<Vulkan-Loader checkout> and -DMOLTENVK=<MoltenVK checkout>")
endif()
file(REAL_PATH "${LOADER}" loader)
file(REAL_PATH "${MOLTENVK}" moltenvk)

# Each upstream license and the name it is kept under.
set(copies
    "${loader}/LICENSE.txt|Vulkan-Loader-LICENSE.txt"
    "${moltenvk}/LICENSE|MoltenVK-LICENSE.txt")
foreach(copy IN LISTS copies)
    string(REPLACE "|" ";" copy "${copy}")
    list(GET copy 0 from)
    if(NOT EXISTS "${from}")
        message(FATAL_ERROR "${from} is missing: pass the roots of the Vulkan-Loader and MoltenVK checkouts")
    endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/VendorCopy.cmake")
set(target "${RAVEN_VENDOR_REPOSITORY}/ThirdParty/VulkanRuntime")
file(MAKE_DIRECTORY "${target}")
file(GLOB children LIST_DIRECTORIES true "${target}/*")
foreach(child IN LISTS children)
    get_filename_component(name "${child}" NAME)
    if(NOT name STREQUAL "README.md")
        file(REMOVE_RECURSE "${child}")
    endif()
endforeach()
foreach(copy IN LISTS copies)
    string(REPLACE "|" ";" copy "${copy}")
    list(GET copy 0 from)
    list(GET copy 1 name)
    file(COPY_FILE "${from}" "${target}/${name}" ONLY_IF_DIFFERENT)
endforeach()
raven_vendor_manifest(VulkanRuntime)
message(STATUS "Next: if either license changed, check that docs/PlayerBuild.md still describes what macOS players carry")
