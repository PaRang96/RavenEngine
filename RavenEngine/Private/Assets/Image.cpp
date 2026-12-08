#include "Assets/ImageSource.hpp"

#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
// Radiance HDR for sky photographs (docs/VisualQualityDesign.md, V4).
#define STBI_ONLY_HDR
#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#define STBI_MAX_DIMENSIONS 16384
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace Raven::Images
{
	namespace
	{
		// IEEE half precision, rounded to nearest; values beyond its range become its largest.
		std::uint16_t ToHalf(float value)
		{
			const auto bits = std::bit_cast<std::uint32_t>(value);
			const std::uint32_t sign = (bits >> 16) & 0x8000u;
			const std::int32_t exponent = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
			std::uint32_t mantissa = bits & 0x7FFFFFu;
			if (((bits >> 23) & 0xFFu) == 0xFFu)
				return static_cast<std::uint16_t>(sign | (mantissa != 0 ? 0x7E00u : 0x7BFFu));
			if (exponent >= 31)
				return static_cast<std::uint16_t>(sign | 0x7BFFu);
			if (exponent <= 0)
			{
				if (exponent < -10)
					return static_cast<std::uint16_t>(sign);
				mantissa |= 0x800000u;
				const auto shift = static_cast<std::uint32_t>(14 - exponent);
				std::uint32_t half = mantissa >> shift;
				if ((mantissa >> (shift - 1)) & 1u)
					++half;
				return static_cast<std::uint16_t>(sign | half);
			}
			std::uint32_t half = (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13);
			if (mantissa & 0x1000u)
				++half;
			return static_cast<std::uint16_t>(sign | std::min(half, 0x7BFFu));
		}

		std::uint32_t ReadBigEndian(std::span<const std::byte> bytes)
		{
			std::uint32_t value = 0;
			for (const auto byte : bytes.first<4>())
				value = (value << 8) | std::to_integer<std::uint32_t>(byte);
			return value;
		}

		constexpr std::array<std::uint32_t, 256> BuildCrcTable()
		{
			std::array<std::uint32_t, 256> table{};
			for (std::uint32_t index = 0; index < table.size(); ++index)
			{
				std::uint32_t crc = index;
				for (int bit = 0; bit < 8; ++bit)
					crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
				table[index] = crc;
			}
			return table;
		}

		std::uint32_t ComputeCrc(std::span<const std::byte> bytes)
		{
			constexpr auto Table = BuildCrcTable();
			std::uint32_t crc = 0xffffffffu;
			for (const auto byte : bytes)
			{
				const auto index = (crc ^ std::to_integer<std::uint32_t>(byte)) & 0xffu;
				crc = (crc >> 8) ^ Table[index];
			}
			return crc ^ 0xffffffffu;
		}

		void ValidatePng(std::span<const std::byte> bytes)
		{
			constexpr std::array Signature{ std::byte{0x89}, std::byte{'P'}, std::byte{'N'},
				std::byte{'G'}, std::byte{0x0d}, std::byte{0x0a}, std::byte{0x1a}, std::byte{0x0a} };
			if (bytes.size() < Signature.size() ||
				!std::equal(Signature.begin(), Signature.end(), bytes.begin()))
				throw std::runtime_error("expected a PNG signature");

			// The image decoder handles pixel data. Verify the complete saved stream first.
			bytes = bytes.subspan(Signature.size());
			while (bytes.size() >= 12)
			{
				const auto length = ReadBigEndian(bytes);
				if (length > bytes.size() - 12)
					break;
				const auto chunk = bytes.subspan(4, static_cast<std::size_t>(length) + 4);
				if (ComputeCrc(chunk) != ReadBigEndian(bytes.subspan(chunk.size() + 4)))
					throw std::runtime_error("PNG chunk checksum mismatch");
				bytes = bytes.subspan(chunk.size() + 8);
				if (ReadBigEndian(chunk) == 0x49454e44u) // IEND
				{
					if (length == 0 && bytes.empty())
						return;
					throw std::runtime_error("invalid PNG end chunk");
				}
			}
			throw std::runtime_error("incomplete PNG stream");
		}

		// A JPEG stream starts with its start-of-image marker and ends with its end-of-image marker; an editor
		// still writing the file has not written the end yet. Zero padding after the end is tolerated.
		void ValidateJpeg(std::span<const std::byte> bytes)
		{
			if (bytes.size() < 4 || bytes[0] != std::byte{0xff} || bytes[1] != std::byte{0xd8} || bytes[2] != std::byte{0xff})
				throw std::runtime_error("expected a JPEG start-of-image marker");
			while (bytes.size() > 2 && bytes.back() == std::byte{0})
				bytes = bytes.first(bytes.size() - 1);
			if (bytes[bytes.size() - 2] != std::byte{0xff} || bytes.back() != std::byte{0xd9})
				throw std::runtime_error("incomplete JPEG stream");
		}

		constexpr std::size_t MaxEncodedBytes = 64 * 1024 * 1024;
		constexpr std::uint64_t MaxDecodedBytes = 256 * 1024 * 1024;

		std::runtime_error ImageError(const std::filesystem::path& path, const std::string& reason)
		{
			return std::runtime_error("Cannot load image: " + PathToUtf8(path) + ": " + reason);
		}

		std::string DecoderError()
		{
			const char* reason = stbi_failure_reason();
			return reason ? reason : "PNG/JPEG decoding failed";
		}
	}

	ImageData Decode(std::span<const std::byte> bytes, const std::filesystem::path& attemptedPath,
		ImageLoadOptions options)
	{
		if (bytes.empty())
			throw ImageError(attemptedPath, "Image file is empty");
		if (bytes.size() > MaxEncodedBytes || bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
			throw ImageError(attemptedPath, "Encoded image exceeds the 64 MiB limit");

		const auto* encoded = reinterpret_cast<const stbi_uc*>(bytes.data());
		const int encodedLength = static_cast<int>(bytes.size());
		int width = 0;
		int height = 0;
		if (!stbi_info_from_memory(encoded, encodedLength, &width, &height, nullptr))
			throw ImageError(attemptedPath, DecoderError());
		if (width <= 0 || height <= 0 || width > STBI_MAX_DIMENSIONS || height > STBI_MAX_DIMENSIONS)
			throw ImageError(attemptedPath, "Image dimensions must be between 1 and 16384");
		const auto pixelBytes = std::uint64_t{ static_cast<std::uint32_t>(width) } *
			static_cast<std::uint32_t>(height) * 4;
		if (pixelBytes > MaxDecodedBytes || pixelBytes > std::numeric_limits<std::size_t>::max())
			throw ImageError(attemptedPath, "Decoded RGBA8 image exceeds the 256 MiB limit");
		if (stbi_is_16_bit_from_memory(encoded, encodedLength))
			throw ImageError(attemptedPath, "16-bit images are not supported by the RGBA8 loader");
		if (stbi_is_hdr_from_memory(encoded, encodedLength))
			throw ImageError(attemptedPath, "a high-dynamic-range image is a sky, not a texture");

		// Keep decoder options local to this call's thread, including CgBI PNG normalization.
		stbi_set_flip_vertically_on_load_thread(0);
		stbi_convert_iphone_png_to_rgb_thread(1);
		stbi_set_unpremultiply_on_load_thread(1);
		int decodedWidth = 0;
		int decodedHeight = 0;
		const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(
			stbi_load_from_memory(encoded, encodedLength, &decodedWidth, &decodedHeight, nullptr, STBI_rgb_alpha),
			&stbi_image_free);
		if (!decoded)
			throw ImageError(attemptedPath, DecoderError());
		if (decodedWidth != width || decodedHeight != height)
			throw ImageError(attemptedPath, "Decoded dimensions differ from the image header");

		ImageData image;
		image.Width = static_cast<std::uint32_t>(width);
		image.Height = static_cast<std::uint32_t>(height);
		image.Pixels.resize(static_cast<std::size_t>(pixelBytes));
		std::memcpy(image.Pixels.data(), decoded.get(), image.Pixels.size());
#if defined(RAVEN_DEVELOPMENT)
		if (options.WarnIfNonPowerOfTwo &&
			(!std::has_single_bit(image.Width) || !std::has_single_bit(image.Height)))
		{
			Log(LogLevel::Warning, "Non-power-of-two source image: " + PathToUtf8(attemptedPath) +
				" (" + std::to_string(image.Width) + " x " + std::to_string(image.Height) + ").");
		}
#else
		(void)options;
#endif
		return image;
	}

	SkyImage DecodeSky(std::span<const std::byte> bytes, const std::filesystem::path& attemptedPath)
	{
		if (bytes.empty() || bytes.size() > MaxSkyFileBytes || bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
			throw ImageError(attemptedPath, "A sky image must be between 1 byte and 256 MiB");
		const auto* encoded = reinterpret_cast<const stbi_uc*>(bytes.data());
		const int encodedLength = static_cast<int>(bytes.size());
		if (!stbi_is_hdr_from_memory(encoded, encodedLength))
			throw ImageError(attemptedPath, "a sky must be a Radiance HDR (.hdr) image");
		int width = 0;
		int height = 0;
		if (!stbi_info_from_memory(encoded, encodedLength, &width, &height, nullptr))
			throw ImageError(attemptedPath, DecoderError());
		// An equirectangular sky is twice as wide as tall.
		if (width < 16 || height < 8 || width != height * 2 || width > static_cast<int>(MaxSkyWidth))
			throw ImageError(attemptedPath, "A sky must be an equirectangular image twice as wide as tall, 16 to 8192 wide");
		stbi_set_flip_vertically_on_load_thread(0);
		int decodedWidth = 0;
		int decodedHeight = 0;
		std::unique_ptr<float, decltype(&stbi_image_free)> decoded(
			stbi_loadf_from_memory(encoded, encodedLength, &decodedWidth, &decodedHeight, nullptr, 3), &stbi_image_free);
		if (!decoded)
			throw ImageError(attemptedPath, DecoderError());
		if (decodedWidth != width || decodedHeight != height)
			throw ImageError(attemptedPath, "Decoded dimensions differ from the image header");

		SkyImage sky;
		sky.Width = static_cast<std::uint32_t>(width);
		sky.Height = static_cast<std::uint32_t>(height);
		const std::size_t texels = std::size_t{ sky.Width } * sky.Height;
		sky.Pixels.resize(texels * 4);
		std::vector<float> luminance(texels);
		std::size_t brightest = 0;
		for (std::size_t texel = 0; texel < texels; ++texel)
		{
			const float* rgb = decoded.get() + texel * 3;
			const float r = std::isfinite(rgb[0]) ? std::max(rgb[0], 0.0f) : 0.0f;
			const float g = std::isfinite(rgb[1]) ? std::max(rgb[1], 0.0f) : 0.0f;
			const float b = std::isfinite(rgb[2]) ? std::max(rgb[2], 0.0f) : 0.0f;
			sky.Pixels[texel * 4 + 0] = ToHalf(r);
			sky.Pixels[texel * 4 + 1] = ToHalf(g);
			sky.Pixels[texel * 4 + 2] = ToHalf(b);
			sky.Pixels[texel * 4 + 3] = ToHalf(1.0f);
			luminance[texel] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
			if (luminance[texel] > luminance[brightest])
				brightest = texel;
		}
		// The decoder's floats are not needed past here: freed before the median's copy, so loading needs at most
		// 24 bytes a texel (CQ2-ASSET-14).
		decoded.reset();
		// The sun is a few texels thousands of times brighter than the rest: anything above 64 times the median
		// counts as sun, and the mean over the sphere weighs each row by the solid angle it covers.
		std::vector<float> sorted(luminance);
		std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(texels / 2), sorted.end());
		const float median = std::max(sorted[texels / 2], 1.0e-6f);
		sky.ClampLuminance = 64.0f * median;
		double weighted = 0.0;
		double weights = 0.0;
		for (std::uint32_t row = 0; row < sky.Height; ++row)
		{
			const double solidAngle = std::sin((static_cast<double>(row) + 0.5) / sky.Height * 3.14159265358979);
			for (std::uint32_t column = 0; column < sky.Width; ++column)
			{
				weighted += solidAngle * std::min(luminance[std::size_t{ row } * sky.Width + column], sky.ClampLuminance);
				weights += solidAngle;
			}
		}
		sky.AverageLuminance = static_cast<float>(std::max(weighted / weights, 1.0e-6));
		const double u = (static_cast<double>(brightest % sky.Width) + 0.5) / sky.Width;
		const double v = (static_cast<double>(brightest / sky.Width) + 0.5) / sky.Height;
		const double azimuth = (0.5 - u) * 2.0 * 3.14159265358979;
		const double zenith = v * 3.14159265358979;
		sky.SunDirection = { static_cast<float>(std::cos(azimuth) * std::sin(zenith)),
			static_cast<float>(std::sin(azimuth) * std::sin(zenith)), static_cast<float>(std::cos(zenith)) };
		return sky;
	}

	ImageData DecodeTextureImage(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		// PNG and JPEG (docs/ImageLoading.md); the complete stream is verified before decoding, so a file
		// still being saved is retried rather than shown half written.
		if (bytes.size() >= 2 && bytes[0] == std::byte{0xff} && bytes[1] == std::byte{0xd8})
			ValidateJpeg(bytes);
		else
			ValidatePng(bytes);
		return Decode(bytes, path);
	}
}
