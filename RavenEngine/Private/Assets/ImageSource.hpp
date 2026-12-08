#pragma once

#include "Raven/Assets/Image.hpp"
#include "Raven/Renderer/SkyImage.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace Raven::Images
{
	// The largest sky photograph (owner, 2026-12-06; docs/LightingGuide.md): 8,192 pixels wide, where one photo pixel
	// meets about one screen pixel at 2560 x 1440 and a 60-degree view, in a file of up to 256 MiB, which 8K photographs
	// fit. A sky that size takes 256 MiB of video memory and 0.8 to 1 GB of memory while it decodes.
	inline constexpr std::uint32_t MaxSkyWidth = 8192;
	inline constexpr std::size_t MaxSkyFileBytes = 256 * 1024 * 1024;

	ImageData Decode(std::span<const std::byte> bytes, const std::filesystem::path& source,
		ImageLoadOptions options = {});
	// A texture asset's PNG or JPEG file (docs/ImageLoading.md). The complete stream is verified before
	// decoding, so a file still being saved is retried rather than shown half written.
	ImageData DecodeTextureImage(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// A Radiance HDR sky photograph (docs/VisualQualityDesign.md, V4), with its brightness and its sun measured.
	SkyImage DecodeSky(std::span<const std::byte> bytes, const std::filesystem::path& source);
}
