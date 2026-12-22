#include "Editor/EditorSaving.hpp"

#include "Core/JobSystem.hpp"
#include "Raven/Core/Files.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace Raven
{
	namespace
	{
		constexpr std::string_view CopyExtension = ".ravenscene";

		// The copy's time from its name: UTC milliseconds since 1970, fifteen digits.
		std::optional<RecoveryStore::Clock::time_point> ParseTime(const std::filesystem::path& path)
		{
			if (path.extension() != CopyExtension)
				return std::nullopt;
			const auto stem = path.stem().string();
			std::int64_t milliseconds = 0;
			const auto [end, error] = std::from_chars(stem.data(), stem.data() + stem.size(), milliseconds);
			if (error != std::errc{} || end != stem.data() + stem.size() || milliseconds < 0)
				return std::nullopt;
			return RecoveryStore::Clock::time_point(std::chrono::duration_cast<RecoveryStore::Clock::duration>(
				std::chrono::milliseconds(milliseconds)));
		}

		std::vector<RecoveryStore::Copy> ListFolder(const std::filesystem::path& folder)
		{
			std::vector<RecoveryStore::Copy> copies;
			std::error_code error;
			for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
				if (const auto time = ParseTime(entry->path()); time && entry->is_regular_file(error))
					copies.push_back({ entry->path(), *time });
			std::sort(copies.begin(), copies.end(), [](const auto& left, const auto& right) { return left.Time < right.Time; });
			return copies;
		}

		void RemoveFolderIfEmpty(const std::filesystem::path& folder)
		{
			std::error_code error;
			if (std::filesystem::is_empty(folder, error) && !error)
				std::filesystem::remove(folder, error);
		}
	}

	std::filesystem::path RecoveryStore::GetFolder(AssetId scene) const
	{
		if (!IsEnabled())
			throw std::logic_error("Recovery copies are off");
		return m_Root / scene.ToString();
	}

	std::filesystem::path RecoveryStore::Write(AssetId scene, std::span<const std::byte> bytes, Clock::time_point time,
		std::uint32_t keep, const std::filesystem::path& offered)
	{
		const auto folder = GetFolder(scene);
		std::filesystem::create_directories(folder);
		auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
		// Two copies in one millisecond (a clock set back): the later one takes the next free name.
		const auto copies = ListFolder(folder);
		if (!copies.empty())
			milliseconds = std::max(milliseconds,
				std::chrono::duration_cast<std::chrono::milliseconds>(copies.back().Time.time_since_epoch()).count() + 1);
		const auto path = folder / std::format("{:015}{}", milliseconds, CopyExtension);
		Files::WriteAtomic(path, bytes);
		auto all = ListFolder(folder);
		std::erase_if(all, [&](const Copy& copy) { return copy.Path == offered; });
		const auto excess = all.size() - std::min<std::size_t>(all.size(), std::max<std::uint32_t>(keep, 1));
		for (std::size_t index = 0; index < excess; ++index)
		{
			std::error_code error;
			std::filesystem::remove(all[index].Path, error);
		}
		return path;
	}

	std::vector<RecoveryStore::Copy> RecoveryStore::List(AssetId scene) const
	{
		return IsEnabled() ? ListFolder(GetFolder(scene)) : std::vector<Copy>{};
	}

	std::optional<RecoveryStore::Copy> RecoveryStore::FindNewest(AssetId scene) const
	{
		auto copies = List(scene);
		if (copies.empty())
			return std::nullopt;
		return std::move(copies.back());
	}

	std::size_t RecoveryStore::Remove(AssetId scene)
	{
		std::size_t removed = 0;
		for (const auto& copy : List(scene))
		{
			std::error_code error;
			removed += std::filesystem::remove(copy.Path, error) ? 1 : 0;
		}
		if (IsEnabled())
			RemoveFolderIfEmpty(GetFolder(scene));
		return removed;
	}

	std::size_t RecoveryStore::RemoveOlderThan(Clock::time_point cutoff)
	{
		if (!IsEnabled())
			return 0;
		std::size_t removed = 0;
		std::error_code error;
		for (std::filesystem::directory_iterator scene(m_Root, error), end; !error && scene != end; scene.increment(error))
		{
			std::error_code inner;
			if (!scene->is_directory(inner))
				continue;
			for (const auto& copy : ListFolder(scene->path()))
				if (copy.Time < cutoff)
					removed += std::filesystem::remove(copy.Path, inner) ? 1 : 0;
			RemoveFolderIfEmpty(scene->path());
		}
		return removed;
	}

	SceneWriter::~SceneWriter()
	{
		static_cast<void>(Finish());
	}

	void SceneWriter::Start(SceneFile file, Write write)
	{
		if (m_Started)
			throw std::logic_error("A scene write is still in progress");
		m_File = std::move(file);
		m_Write = std::move(write);
		m_Result = {};
		m_Done.store(false, std::memory_order_relaxed);
		m_Started = true;
		if (m_Workers)
			m_Workers->Submit(&SceneWriter::Run, this, 0, JobSystem::Priority::Background);
		else
			Run(this, 0);
	}

	void SceneWriter::Run(void* context, std::uint32_t) noexcept
	{
		auto& writer = *static_cast<SceneWriter*>(context);
		const auto start = std::chrono::steady_clock::now();
		try
		{
			const auto bytes = writer.m_File.Encode();
			writer.m_Result.Bytes = bytes.size();
			writer.m_Write(bytes);
		}
		catch (const std::exception& error)
		{
			writer.m_Result.Error = error.what();
		}
		catch (...)
		{
			writer.m_Result.Error = "unknown error";
		}
		writer.m_Result.Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		// The job's last touch of the writer: once the owner sees it, it may take the result, start the next write or
		// destroy the writer, so nothing (not even a notify) follows.
		writer.m_Done.store(true, std::memory_order_release);
	}

	std::optional<SceneWriter::Result> SceneWriter::Take()
	{
		if (!m_Started || !m_Done.load(std::memory_order_acquire))
			return std::nullopt;
		m_Started = false;
		// The captured scene can be large; it is not kept past its write.
		m_File = {};
		m_Write = {};
		return std::move(m_Result);
	}

	std::optional<SceneWriter::Result> SceneWriter::Finish()
	{
		if (!m_Started)
			return std::nullopt;
		// Rare (a save while a write runs, and exit): the wait polls rather than have the job notify after its last touch.
		while (!m_Done.load(std::memory_order_acquire))
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return Take();
	}
}
