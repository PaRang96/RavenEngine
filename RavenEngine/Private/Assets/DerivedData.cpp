#include "Assets/DerivedData.hpp"

#include "Core/ByteFormat.hpp"
#include "Platform/PlatformFiles.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/ECS/Component.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <system_error>

namespace Raven
{
	namespace
	{
		// An entry's file (file format; never change): the magic, the key text's length and text, the payload's length
		// and StoredDigest, then the payload, all little-endian.
		constexpr std::array<char, 8> Magic{ 'R', 'A', 'V', 'E', 'N', 'D', 'D', '1' };
		constexpr std::string_view EntryExtension = ".ravenderived";
		// The largest entry read back: a mesh of a few million vertices.
		constexpr std::size_t MaxEntryBytes = std::size_t{ 1 } << 30;
		constexpr std::string_view SweepMarker = "last-sweep";

		bool OlderThan(const std::filesystem::path& file, std::filesystem::file_time_type limit) noexcept
		{
			std::error_code error;
			const auto written = std::filesystem::last_write_time(file, error);
			return !error && written < limit;
		}

		std::uint32_t ReadDays(const char* text) noexcept
		{
			std::uint32_t days = 0;
			const auto* end = text + std::strlen(text);
			const auto [read, error] = std::from_chars(text, end, days);
			return error == std::errc{} && read == end && days >= 1 && days <= 3650 ? days : DerivedDataStore::DefaultUnusedDays;
		}
	}

	std::string DerivedKey::Name() const
	{
		// File format; never change.
		const auto first = ECS::Detail::StableHash(Text);
		const auto second = ECS::Detail::StableHash(Text, first ^ 0x9e3779b97f4a7c15ull);
		constexpr char Hex[] = "0123456789abcdef";
		std::string name;
		for (const auto value : { first, second })
			for (int shift = 60; shift >= 0; shift -= 4)
				name += Hex[(value >> shift) & 0xf];
		return name;
	}

	std::uint64_t StoredDigest(std::span<const std::byte> bytes) noexcept
	{
		// File format; never change. Eight bytes a step with a multiply and a rotate, then the splitmix64 finalizer.
		constexpr std::uint64_t Multiplier = 0x9E3779B185EBCA87ull;
		constexpr std::uint64_t Mixer = 0xC2B2AE3D27D4EB4Full;
		std::uint64_t hash = 0x27D4EB2F165667C5ull ^ (bytes.size() * Multiplier);
		std::size_t offset = 0;
		for (; offset + 8 <= bytes.size(); offset += 8)
		{
			std::uint64_t word = 0;
			std::memcpy(&word, bytes.data() + offset, 8);
			hash = std::rotl(hash ^ (word * Mixer), 31) * Multiplier;
		}
		for (; offset < bytes.size(); ++offset)
			hash = std::rotl(hash ^ (static_cast<std::uint64_t>(bytes[offset]) * Mixer), 11) * Multiplier;
		hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ull;
		hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebull;
		return hash ^ (hash >> 31);
	}

	DerivedDataStore::DerivedDataStore(std::filesystem::path root, bool writable, std::uint32_t unusedDays)
		: m_Root(std::move(root)), m_Writable(writable), m_UnusedDays(unusedDays)
	{
		if (!m_Writable || m_UnusedDays == 0)
			return;
		m_Sweep = std::jthread([root = m_Root, days = m_UnusedDays](std::stop_token stop)
			{
				try
				{
					// Once a day at most, so starting many sessions costs one sweep.
					const auto marker = root / SweepMarker;
					std::error_code error;
					if (std::filesystem::exists(marker, error) &&
						!OlderThan(marker, std::filesystem::file_time_type::clock::now() - std::chrono::hours(24)))
						return;
					const auto removed = RemoveUnusedEntries(root, days, stop);
					if (stop.stop_requested())
						return;
					std::filesystem::create_directories(root, error);
					Files::WriteAtomic(marker, {});
					if (removed != 0)
						Log(LogLevel::Info, "Derived data: removed " + std::to_string(removed) + " entries unused for " +
							std::to_string(days) + " days from " + PathToUtf8(root));
				}
				catch (const std::exception& problem)
				{
					try
					{
						Log(LogLevel::Warning, std::string("Derived data: the cleanup stopped: ") + problem.what());
					}
					catch (...)
					{
					}
				}
				catch (...)
				{
				}
			});
	}

	DerivedDataStore::~DerivedDataStore() = default;

	std::filesystem::path DerivedDataStore::EntryPath(const DerivedKey& key) const
	{
		const auto name = key.Name();
		return m_Root / name.substr(0, 2) / PathFromUtf8(name + std::string(EntryExtension));
	}

	std::optional<std::vector<std::byte>> DerivedDataStore::Read(const DerivedKey& key) const noexcept
	{
		try
		{
			const auto path = EntryPath(key);
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error))
				return std::nullopt;
			auto bytes = Files::ReadBinary(path, MaxEntryBytes);
			std::span<const std::byte> rest = bytes;
			std::array<char, 8> magic{};
			std::uint32_t keySize = 0;
			if (!ByteFormat::Take(rest, magic) || magic != Magic || !ByteFormat::Take(rest, keySize) || rest.size() < keySize ||
				std::string_view(reinterpret_cast<const char*>(rest.data()), keySize) != key.Text)
				return std::nullopt;
			rest = rest.subspan(keySize);
			std::uint64_t size = 0, digest = 0;
			if (!ByteFormat::Take(rest, size) || !ByteFormat::Take(rest, digest) || rest.size() != size ||
				StoredDigest(rest) != digest)
			{
				Log(LogLevel::Warning, "Derived data: " + PathToUtf8(path) + " is damaged; it is made again");
				return std::nullopt;
			}
			// Marks it used, for the cleanup.
			if (m_Writable)
				std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now(), error);
			bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() - rest.size()));
			return bytes;
		}
		catch (...)
		{
			return std::nullopt;
		}
	}

	bool DerivedDataStore::Write(const DerivedKey& key, std::span<const std::byte> bytes) const noexcept
	{
		if (!m_Writable)
			return false;
		try
		{
			std::vector<std::byte> entry;
			entry.reserve(Magic.size() + key.Text.size() + bytes.size() + 32);
			ByteFormat::Append(entry, Magic);
			ByteFormat::Append(entry, static_cast<std::uint32_t>(key.Text.size()));
			const auto* text = reinterpret_cast<const std::byte*>(key.Text.data());
			entry.insert(entry.end(), text, text + key.Text.size());
			ByteFormat::Append(entry, static_cast<std::uint64_t>(bytes.size()));
			ByteFormat::Append(entry, StoredDigest(bytes));
			entry.insert(entry.end(), bytes.begin(), bytes.end());
			const auto path = EntryPath(key);
			std::filesystem::create_directories(path.parent_path());
			Files::WriteAtomic(path, entry);
			return true;
		}
		catch (const std::exception& problem)
		{
			// Once per session: a full or read-only disk would otherwise log every asset.
			static std::atomic_flag logged;
			if (!logged.test_and_set())
				try
				{
					Log(LogLevel::Warning, std::string("Derived data: an entry could not be kept, so it is made again next "
						"time: ") + problem.what());
				}
				catch (...)
				{
				}
		}
		catch (...)
		{
		}
		return false;
	}

	std::filesystem::path DevelopmentDerivedDataFolder()
	{
		if (auto folder = Platform::GetEnvironmentPath("RAVEN_DERIVED_DATA"))
		{
			// A relative folder would move with the working directory, and the clear command with it.
			if (!folder->is_absolute())
				throw std::invalid_argument("RAVEN_DERIVED_DATA must name an absolute folder, not " + PathToUtf8(*folder));
			return folder->lexically_normal();
		}
		return Paths::GetUserDataDirectory() / "RavenEngine" / "DerivedData";
	}

	std::optional<std::filesystem::path> FindDevelopmentDerivedData() noexcept
	{
		try
		{
			return DevelopmentDerivedDataFolder();
		}
		catch (const std::exception& problem)
		{
			try
			{
				Log(LogLevel::Warning, std::string("No folder for derived data, so meshes are made each time: ") + problem.what());
			}
			catch (...)
			{
			}
		}
		catch (...)
		{
		}
		return std::nullopt;
	}

	std::uint32_t DevelopmentUnusedDays()
	{
		const char* days = std::getenv("RAVEN_DERIVED_DATA_DAYS");
		return days && *days ? ReadDays(days) : DerivedDataStore::DefaultUnusedDays;
	}

	std::size_t RemoveUnusedEntries(const std::filesystem::path& root, std::uint32_t unusedDays, std::stop_token stop)
	{
		const auto now = std::filesystem::file_time_type::clock::now();
		const auto unused = now - std::chrono::days(unusedDays);
		const auto unfinished = now - std::chrono::days(1);
		std::vector<std::filesystem::path> doomed;
		std::error_code error;
		for (std::filesystem::recursive_directory_iterator it(root, error), end; !error && it != end && !stop.stop_requested();
			it.increment(error))
		{
			if (!it->is_regular_file(error))
				continue;
			const auto name = PathToUtf8(it->path().filename());
			if ((name.ends_with(EntryExtension) && OlderThan(it->path(), unused)) ||
				(name.find(Files::UnfinishedSaveMark) != std::string::npos && OlderThan(it->path(), unfinished)))
				doomed.push_back(it->path());
		}
		std::size_t removed = 0;
		for (const auto& file : doomed)
		{
			if (stop.stop_requested())
				break;
			removed += std::filesystem::remove(file, error) ? 1 : 0;
		}
		return removed;
	}

	std::size_t ClearDerivedData(const std::filesystem::path& root)
	{
		// Only what a store makes: its entry folders' entries and unfinished files, then the folders left empty, and the
		// cleanup's marker. Anything else in the folder stays.
		const auto owned = [](const std::filesystem::path& file)
		{
			const auto name = PathToUtf8(file.filename());
			return name.ends_with(EntryExtension) || name.find(Files::UnfinishedSaveMark) != std::string::npos;
		};
		const auto entryFolder = [](const std::filesystem::path& folder)
		{
			const auto name = PathToUtf8(folder.filename());
			return name.size() == 2 && std::ranges::all_of(name, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
		};
		std::vector<std::filesystem::path> files, folders;
		std::error_code error;
		for (std::filesystem::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
			if (it->is_directory(error) && entryFolder(it->path()))
			{
				folders.push_back(it->path());
				for (std::filesystem::directory_iterator inner(it->path(), error); !error && inner != end; inner.increment(error))
					if (inner->is_regular_file(error) && owned(inner->path()))
						files.push_back(inner->path());
			}
			else if (it->is_regular_file(error) && (owned(it->path()) || it->path().filename() == SweepMarker))
				files.push_back(it->path());
		std::size_t removed = 0;
		for (const auto& file : files)
		{
			if (std::filesystem::remove(file, error))
				++removed;
			else if (error)
				throw std::runtime_error("Cannot remove " + PathToUtf8(file) + ": " + error.message());
		}
		for (const auto& folder : folders)
			if (std::filesystem::is_empty(folder, error))
				std::filesystem::remove(folder, error);
		return removed;
	}
}
