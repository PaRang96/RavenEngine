#include "Renderer/Vulkan/VulkanSmaaTextures.hpp"

// The only file that includes SMAA's texture headers (ThirdParty/smaa/README.md).
#include "Textures/AreaTex.h"
#include "Textures/SearchTex.h"

#include <span>

namespace Raven
{
	namespace
	{
		SmaaTexturePixels Expand(std::span<const unsigned char> bytes, std::uint32_t width, std::uint32_t height,
			std::uint32_t channels)
		{
			SmaaTexturePixels result{ width, height, std::vector<std::byte>(std::size_t{ width } * height * 4) };
			for (std::size_t texel = 0; texel < std::size_t{ width } * height; ++texel)
				for (std::uint32_t channel = 0; channel < channels; ++channel)
					result.Pixels[texel * 4 + channel] = static_cast<std::byte>(bytes[texel * channels + channel]);
			return result;
		}
	}

	SmaaTexturePixels GetSmaaAreaTexture()
	{
		static_assert(sizeof(areaTexBytes) == AREATEX_SIZE);
		return Expand(areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, 2);
	}

	SmaaTexturePixels GetSmaaSearchTexture()
	{
		static_assert(sizeof(searchTexBytes) == SEARCHTEX_SIZE);
		return Expand(searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1);
	}
}
