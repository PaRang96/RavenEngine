#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <vector>

// A fast 64-bit digest of bytes, for in-memory change detection only: file watching, module stamps,
// one process comparing data with itself. It is never written to a file and never compiled into a game
// module, so it may change with any engine version (CodingRules.md, rule 4; CQ2-X-06). Values that are
// stored or shared across builds use ECS::Detail::StableHash instead.
//
// Four independent lanes read eight bytes each per round, so the loop runs at several bytes per cycle
// instead of one multiply per byte. It is not a cryptographic hash and not a published algorithm's
// value; only equality matters.
namespace Raven
{
	class ContentDigest
	{
	public:
		void Append(std::span<const std::byte> bytes) noexcept
		{
			m_Length += bytes.size();
			if (m_Pending != 0)
			{
				const auto take = std::min(bytes.size(), Stripe - m_Pending);
				std::memcpy(m_Tail.data() + m_Pending, bytes.data(), take);
				m_Pending += take;
				bytes = bytes.subspan(take);
				if (m_Pending < Stripe)
					return;
				Round(m_Tail.data());
				m_Pending = 0;
			}
			while (bytes.size() >= Stripe)
			{
				Round(bytes.data());
				bytes = bytes.subspan(Stripe);
			}
			std::memcpy(m_Tail.data(), bytes.data(), bytes.size());
			m_Pending = bytes.size();
		}

		std::uint64_t Finish() const noexcept
		{
			std::uint64_t digest = std::rotl(m_Lanes[0], 1) + std::rotl(m_Lanes[1], 7) +
				std::rotl(m_Lanes[2], 12) + std::rotl(m_Lanes[3], 18);
			digest ^= m_Length * PrimeA;
			for (std::size_t offset = 0; offset < m_Pending; offset += 8)
			{
				std::uint64_t word = 0;
				std::memcpy(&word, m_Tail.data() + offset, std::min<std::size_t>(8, m_Pending - offset));
				digest = std::rotl(digest ^ Mix(word), 27) * PrimeA + PrimeD;
			}
			digest ^= digest >> 33;
			digest *= PrimeB;
			digest ^= digest >> 29;
			digest *= PrimeC;
			return digest ^ (digest >> 32);
		}

		static std::uint64_t Of(std::span<const std::byte> bytes) noexcept
		{
			ContentDigest digest;
			digest.Append(bytes);
			return digest.Finish();
		}

		// Reads the whole file; throws when it cannot be opened or read to the end.
		static std::uint64_t OfFile(const std::filesystem::path& path)
		{
			std::ifstream stream(path, std::ios::binary);
			if (!stream)
				throw std::runtime_error("Cannot open a file to digest");
			ContentDigest digest;
			std::vector<char> buffer(256 * 1024);
			while (stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || stream.gcount() > 0)
				digest.Append(std::as_bytes(std::span(buffer.data(), static_cast<std::size_t>(stream.gcount()))));
			if (!stream.eof())
				throw std::runtime_error("Cannot read a file to its end to digest it");
			return digest.Finish();
		}

	private:
		static constexpr std::size_t Stripe = 32;
		static constexpr std::uint64_t PrimeA = 0x9E3779B185EBCA87ull;
		static constexpr std::uint64_t PrimeB = 0xC2B2AE3D27D4EB4Full;
		static constexpr std::uint64_t PrimeC = 0x165667B19E3779F9ull;
		static constexpr std::uint64_t PrimeD = 0x85EBCA77C2B2AE63ull;

		static std::uint64_t Mix(std::uint64_t word) noexcept
		{
			return std::rotl(word * PrimeB, 31) * PrimeA;
		}

		void Round(const std::byte* data) noexcept
		{
			for (std::size_t lane = 0; lane < 4; ++lane)
			{
				std::uint64_t word = 0;
				std::memcpy(&word, data + lane * 8, 8);
				m_Lanes[lane] = std::rotl(m_Lanes[lane] + word * PrimeB, 31) * PrimeA;
			}
		}

		std::array<std::uint64_t, 4> m_Lanes{ PrimeA + PrimeB, PrimeB, 0, 0 - PrimeA };
		std::array<std::byte, Stripe> m_Tail{};
		std::size_t m_Pending = 0;
		std::uint64_t m_Length = 0;
	};
}
