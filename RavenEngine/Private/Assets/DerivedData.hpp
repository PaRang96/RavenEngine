#pragma once

#include "Raven/Core/Api.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The derived-data store (docs/FutureDecisions.md, FD-35 (c); docs/CrowdsDesign.md, section 24): what an importer made
// from its inputs, kept by a key that names every input and version, so the work is done once per machine and copied
// into packaged games. Development reads and writes a per-user folder; a packaged player reads its own copy.
namespace Raven
{
	// What an entry is made from, as text: the kind, the importer's and libraries' versions, the settings and each input
	// file's size and digest. Equal text means equal output. File format; never change how a kind writes its text
	// without changing its versions.
	struct DerivedKey
	{
		std::string Text;

		// The entry's file name: 32 hex digits from two stable hashes of the text. File format; never change.
		RAVEN_API std::string Name() const;
	};

	// A digest of bytes kept in keys on disk, unlike ContentDigest's in-memory one (CodingRules.md, rule 4). File format;
	// never change.
	RAVEN_API std::uint64_t StoredDigest(std::span<const std::byte> bytes) noexcept;

	class DerivedDataStore
	{
	public:
		// Entries live under `root`. A writable store also removes entries unused for `unusedDays` days, once a day at
		// most, on a thread of its own that its destructor stops; 0 days never removes any (a package being staged).
		RAVEN_API DerivedDataStore(std::filesystem::path root, bool writable, std::uint32_t unusedDays = DefaultUnusedDays);
		RAVEN_API ~DerivedDataStore();
		DerivedDataStore(const DerivedDataStore&) = delete;
		DerivedDataStore& operator=(const DerivedDataStore&) = delete;

		// The entry's bytes, or nothing for a missing, damaged or mismatched one. A writable store's read marks the entry
		// used, for the cleanup. Thread-safe.
		RAVEN_API std::optional<std::vector<std::byte>> Read(const DerivedKey& key) const noexcept;
		// Keeps the bytes as the entry, replacing it whole; false when it could not, or the store is read-only. The first
		// failure of a session is logged; nothing is thrown, since a store is only ever a shortcut. Thread-safe.
		RAVEN_API bool Write(const DerivedKey& key, std::span<const std::byte> bytes) const noexcept;
		// Where the entry's file is.
		RAVEN_API std::filesystem::path EntryPath(const DerivedKey& key) const;

		const std::filesystem::path& GetRoot() const noexcept { return m_Root; }
		bool IsWritable() const noexcept { return m_Writable; }

		static constexpr std::uint32_t DefaultUnusedDays = 30;

	private:
		std::filesystem::path m_Root;
		bool m_Writable = false;
		std::uint32_t m_UnusedDays = DefaultUnusedDays;
		std::jthread m_Sweep;
	};

	// The development store's folder: RAVEN_DERIVED_DATA when set, which must be an absolute path, otherwise
	// "RavenEngine/DerivedData" in the per-user data folder (Paths::GetUserDataDirectory). Throws when neither names one.
	// Its age limit: RAVEN_DERIVED_DATA_DAYS when set (1 to 3650), else 30.
	RAVEN_API std::filesystem::path DevelopmentDerivedDataFolder();
	// The same folder, or nothing, with the reason logged, so a session or a package goes on without a store.
	RAVEN_API std::optional<std::filesystem::path> FindDevelopmentDerivedData() noexcept;
	RAVEN_API std::uint32_t DevelopmentUnusedDays();

	// Removes the entries under `root` not used for `unusedDays` days, and half-written files a day old; returns how many
	// files went. Stops early when asked.
	RAVEN_API std::size_t RemoveUnusedEntries(const std::filesystem::path& root, std::uint32_t unusedDays,
		std::stop_token stop = {});
	// Removes the entries under `root`, the store's unfinished files and its cleanup marker, and leaves anything else;
	// returns how many files went.
	RAVEN_API std::size_t ClearDerivedData(const std::filesystem::path& root);
}
