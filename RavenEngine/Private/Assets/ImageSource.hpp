#pragma once

#include "Raven/Assets/Image.hpp"
#include "Raven/Renderer/SkyImage.hpp"

#include <span>

namespace Raven::Images
{
	std::vector<std::byte> ReadEncoded(const std::filesystem::path& path);
	ImageData Decode(std::span<const std::byte> bytes, const std::filesystem::path& source,
		ImageLoadOptions options = {});
	// A Radiance HDR sky photograph (docs/VisualQualityDesign.md, V4), with its brightness and its sun measured.
	SkyImage DecodeSky(std::span<const std::byte> bytes, const std::filesystem::path& source);
}
