#pragma once

#include "Core/ImporterVersions.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/ReloadService.hpp"

#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Raven
{
	// A decoded result that names the other files it was read from (a material shader's includes) as Inputs, with
	// InputContents, one per input, holding what the decode read when the watch knows it.
	template<typename Data>
	concept HasDecodeInputs = requires (Data& data)
	{
		{ data.Inputs } -> std::same_as<std::vector<std::filesystem::path>&>;
		{ data.InputContents } -> std::same_as<std::vector<std::vector<std::byte>>&>;
	};

	// One watched file on the shared reload service (docs/HotReloadDesign.md, H1). A reload
	// worker decodes settled bytes; the consumer takes only the latest decoded result. When Data
	// has Inputs, those files are watched too and follow each successful decode, so editing one
	// decodes the file again (H2; a failed decode keeps the previous list). A reload's result
	// carries the inputs' contents as its import read them, and a watch made from it starts from
	// them, so an edit saved just after the import is still a change (CQ2-RRES-06).
	template<typename Data>
	class SettledFileWatch final : private ReloadConsumer
	{
	public:
		using ReadFile = ReloadInput::ReadFile;
		using DecodeFile = std::function<Data(std::span<const std::byte>, const std::filesystem::path&, std::stop_token)>;

		// importerVersion comes from ImporterVersions.hpp and keys the dependency record (Q4 A+).
		// decode takes the bytes and the path, and optionally the import's stop token.
		// loadedHash is ReloadService::HashContent of loadedBytes when a worker already computed it.
		// inputs are the loaded result's other files, for a Data with Inputs; inputContents, one per input when
		// known, are what the decode read. Unknown contents are read once the watch runs.
		template<typename Decode>
		SettledFileWatch(std::filesystem::path path, std::string_view format, std::uint32_t importerVersion, ReadFile read,
			Decode decode, std::optional<std::vector<std::byte>> loadedBytes = std::nullopt, bool retryFailures = false,
			std::optional<std::uint64_t> loadedHash = std::nullopt, std::vector<std::filesystem::path> inputs = {},
			std::vector<std::vector<std::byte>> inputContents = {})
			: m_Path(std::filesystem::absolute(path)), m_Format(format), m_Read(read), m_Decode(WithStop(std::move(decode)))
		{
			ReloadOptions options;
			options.Name = std::string(format) + " " + PathToUtf8(m_Path);
			options.ImporterVersion = importerVersion;
			options.RetryFailures = retryFailures;
			auto paths = WatchedPaths(inputs);
			const bool known = loadedBytes && !inputs.empty() && inputContents.size() == inputs.size() &&
				paths.size() == inputs.size() + 1;
			std::vector<ReloadInput> subscribed{ ReloadInput{ m_Path, read } };
			if (loadedBytes)
			{
				options.Baseline = ReloadSnapshot{ { std::move(*loadedBytes) }, {} };
				if (known)
					for (std::size_t index = 0; index < inputs.size(); ++index)
					{
						options.Baseline->Contents.push_back(std::move(inputContents[index]));
						subscribed.push_back(ReloadInput{ paths[index + 1], read });
					}
			}
			if (known)
				m_Inputs = std::move(paths);
			// Subscribe hashes the baseline itself unless the hashes cover all of it.
			if (loadedBytes && loadedHash)
				options.BaselineHashes = { *loadedHash };
			// Import calls SetInputs on this subscription, so it starts only once stored (the order
			// ShaderLibrary's programs use).
			options.StartPaused = true;
			m_Subscription = ReloadService::Subscribe(std::move(subscribed), *this, std::move(options));
			FollowInputs(inputs);
			m_Subscription->SetPaused(false);
		}

		~SettledFileWatch()
		{
			// Destroying the subscription waits for an import in progress, which may still call
			// SetInputs through m_Subscription; unique_ptr::reset clears the pointer before it deletes,
			// so delete in place and release the pointer once the wait is over.
			delete m_Subscription.get();
			static_cast<void>(m_Subscription.release());
		}

		SettledFileWatch(const SettledFileWatch&) = delete;
		SettledFileWatch& operator=(const SettledFileWatch&) = delete;

		const std::filesystem::path& GetPath() const noexcept { return m_Path; }
		// The dependency record, for reload diagnostics (docs/HotReloadDesign.md, H7).
		ReloadRecord GetRecord() const { return m_Subscription->GetRecord(); }
		// After publishing a taken result: records the publish time and returns the H7 summary.
		std::string Published(std::chrono::duration<double, std::milli> publish) { return m_Subscription->Published(publish); }

		std::optional<Data> Take()
		{
			const std::scoped_lock lock(m_Mutex);
			return std::exchange(m_Ready, std::nullopt);
		}

	private:
		template<typename Decode>
		static DecodeFile WithStop(Decode decode)
		{
			if constexpr (std::is_invocable_v<Decode&, std::span<const std::byte>, const std::filesystem::path&, std::stop_token>)
				return decode;
			else
				return [decode = std::move(decode)](std::span<const std::byte> bytes, const std::filesystem::path& path,
					std::stop_token) { return decode(bytes, path); };
		}

		std::string Import(const ReloadSnapshot& snapshot, std::stop_token stop) override
		{
			m_Pending = m_Decode(snapshot.Contents.front(), m_Path, stop);
			if constexpr (HasDecodeInputs<Data>)
			{
				// The snapshot holds this import's contents of the paths watched when it started.
				const auto seen = m_Inputs;
				FollowInputs(m_Pending->Inputs);
				m_Pending->Inputs.assign(m_Inputs.begin() + 1, m_Inputs.end());
				m_Pending->InputContents.clear();
				for (const auto& path : m_Pending->Inputs)
				{
					const auto index = static_cast<std::size_t>(std::find(seen.begin(), seen.end(), path) - seen.begin());
					// A file the decode newly included was read just now, so its current contents stand in.
					m_Pending->InputContents.push_back(index < snapshot.Contents.size() ? snapshot.Contents[index] :
						m_Read(path));
				}
			}
			return m_Format + " decoded from " + std::to_string(snapshot.Contents.front().size()) + " bytes";
		}

		// The watched file first, then the other inputs once each.
		std::vector<std::filesystem::path> WatchedPaths(const std::vector<std::filesystem::path>& others) const
		{
			std::vector<std::filesystem::path> paths{ m_Path };
			for (const auto& other : others)
				if (auto path = std::filesystem::absolute(other).lexically_normal();
					std::find(paths.begin(), paths.end(), path) == paths.end())
					paths.push_back(std::move(path));
			return paths;
		}

		// The subscription changes only when the list does.
		void FollowInputs(const std::vector<std::filesystem::path>& others)
		{
			auto paths = WatchedPaths(others);
			if (paths == m_Inputs)
				return;
			std::vector<ReloadInput> inputs;
			for (const auto& path : paths)
				inputs.push_back(ReloadInput{ path, m_Read });
			m_Inputs = std::move(paths);
			m_Subscription->SetInputs(std::move(inputs));
		}

		void Accept(const ReloadRecord&) override
		{
			const std::scoped_lock lock(m_Mutex);
			m_Ready = std::exchange(m_Pending, std::nullopt);
		}

		void Discard() noexcept override
		{
			m_Pending.reset();
		}

		void Changed() noexcept override
		{
			const std::scoped_lock lock(m_Mutex);
			m_Ready.reset();
		}

		const std::filesystem::path m_Path;
		const std::string m_Format;
		const ReadFile m_Read;
		const DecodeFile m_Decode;
		// The watched paths, written by the constructor and then only by the reload worker in Import.
		std::vector<std::filesystem::path> m_Inputs{ m_Path };
		std::mutex m_Mutex;
		std::optional<Data> m_Ready;
		// Written only by the reload worker between Import and Accept or Discard.
		std::optional<Data> m_Pending;
		std::unique_ptr<ReloadSubscription> m_Subscription;
	};
}
