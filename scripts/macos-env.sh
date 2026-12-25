# Source from the repository root: source scripts/macos-env.sh
# Use the SDK matching the active Xcode compiler and locate the Vulkan validation
# layer when the loader opens it by filename: the LunarG SDK's when VULKAN_SDK
# names one that ships it, otherwise Homebrew's vulkan-validationlayers. It also
# points the loader at the SDK's drivers when no other driver folder exists: an
# SDK installed without its system-wide components leaves the loader with no
# driver, and the engine then stops with "Required Vulkan instance extension
# unavailable: VK_KHR_surface". The SDK folder holds MoltenVK and KosmicKrisp, so
# the engine's own choice between them still applies.
if [ "$(uname -s)" != "Darwin" ]; then
    printf '%s\n' 'This environment is for macOS.' >&2
    return 1
fi

raven_macos_sdk="$(xcrun --sdk macosx --show-sdk-path)" || return 1

if [ -n "$VULKAN_SDK" ] && [ -f "$VULKAN_SDK/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json" ]; then
    raven_validation_prefix="$VULKAN_SDK"
elif command -v brew >/dev/null 2>&1 && [ -d "$(brew --prefix vulkan-validationlayers 2>/dev/null)" ]; then
    raven_validation_prefix="$(brew --prefix vulkan-validationlayers)"
else
    printf '%s\n' 'No Vulkan validation layer: set VULKAN_SDK to the LunarG SDK macOS folder or brew install vulkan-validationlayers.' >&2
    unset raven_macos_sdk
    return 1
fi

export SDKROOT="$raven_macos_sdk"
export VK_LAYER_PATH="$raven_validation_prefix/share/vulkan/explicit_layer.d${VK_LAYER_PATH:+:$VK_LAYER_PATH}"
export DYLD_LIBRARY_PATH="$raven_validation_prefix/lib${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"

# Leave any driver setting the user made alone, and add the SDK folder only when
# the loader would otherwise find no driver: the three system folders are where
# it looks by default, so adding the SDK folder there would load the drivers twice.
if [ -z "${VK_DRIVER_FILES+x}" ] && [ -z "${VK_ICD_FILENAMES+x}" ] && [ -z "${VK_ADD_DRIVER_FILES+x}" ] \
    && [ -d "$VULKAN_SDK/share/vulkan/icd.d" ] && [ ! -d /usr/local/share/vulkan/icd.d ] \
    && [ ! -d /etc/vulkan/icd.d ] && [ ! -d "$HOME/.config/vulkan/icd.d" ]; then
    export VK_DRIVER_FILES="$VULKAN_SDK/share/vulkan/icd.d"
fi

unset raven_macos_sdk raven_validation_prefix
