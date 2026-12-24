#include "Raven/Core/GameModule.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/Log.hpp"
#include "Platform/PlatformCapabilities.hpp"
#include "Platform/PlatformProcess.hpp"
#include "Core/ImporterVersions.hpp"
#include "Core/ContentDigest.hpp"
#include "Core/ReloadService.hpp"
#include "Raven/Core/PathText.hpp"
#include "Core/ReloadTrace.hpp"
#include "GameBuildConfig.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace Raven
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		std::atomic<std::uint64_t> NextCopy{ 0 };
		struct FileStamp
		{
			std::filesystem::file_time_type Time{};
			std::uintmax_t Size = 0;
			std::uint64_t Digest = 0;
			bool operator==(const FileStamp&) const = default;
		};

		FileStamp Stamp(const std::filesystem::path& path)
		{
			FileStamp stamp;
			stamp.Time = std::filesystem::last_write_time(path);
			stamp.Size = std::filesystem::file_size(path);
			stamp.Digest = ContentDigest::OfFile(path);
			if (stamp.Time != std::filesystem::last_write_time(path) || stamp.Size != std::filesystem::file_size(path))
				throw std::runtime_error("Game DLL changed during observation; retry reload");
			return stamp;
		}

		// Whether the file still has the stamp's size and write time: an unchanged file needs no new digest.
		bool HasStampMetadata(const std::filesystem::path& path, const FileStamp& stamp)
		{
			std::error_code error;
			const auto time = std::filesystem::last_write_time(path, error);
			if (error)
				return false;
			const auto size = std::filesystem::file_size(path, error);
			return !error && time == stamp.Time && size == stamp.Size;
		}

		bool IsSourceFile(const std::filesystem::path& path)
		{
			const auto extension = path.extension();
			return extension == ".hpp" || extension == ".cpp" || extension == ".cmake" || extension == ".in" ||
				path.filename() == "CMakeLists.txt";
		}

		// The folders CMake lists for this game (WatchedInputs.txt): the game root and the folders of
		// the engine contract inputs (docs/DataModelDesign.md, FD-17).
		std::vector<std::filesystem::path> WatchedFolders(const std::filesystem::path& buildDirectory)
		{
			std::ifstream list(buildDirectory / "WatchedInputs.txt");
			std::vector<std::filesystem::path> folders;
			for (std::string line; std::getline(list, line);)
				if (!line.empty())
					folders.push_back(PathFromUtf8(line));
			if (folders.empty())
				throw std::runtime_error("The game's watched inputs are missing; reconfigure the host");
			return folders;
		}

		// The most diagnostics a failed build's message quotes; the rest stay in AutoBuild.log.
		constexpr std::size_t QuotedBuildDiagnostics = 5;
		// A quoted diagnostic is cut to this many bytes, so one template error cannot fill the panel.
		constexpr std::size_t QuotedDiagnosticLength = 400;

		// The first compiler, linker and CMake errors in a game build's log, with the repository root
		// taken out of their paths. Empty when the log is missing or names no error.
		std::vector<std::string> ReadBuildDiagnostics(const std::filesystem::path& log)
		{
			const std::filesystem::path root(GameBuild::Root);
			std::vector<std::string> roots{ GenericPathToUtf8(root) + "/" };
			if (auto native = PathToUtf8(std::filesystem::path(root).make_preferred()) +
				static_cast<char>(std::filesystem::path::preferred_separator); native != roots.front())
				roots.push_back(std::move(native));
			std::ifstream file(log);
			// A line read ahead while joining an indented cause, given back to the scan.
			std::optional<std::string> held;
			const auto next = [&file, &held](std::string& line)
			{
				if (held)
				{
					line = std::move(*held);
					held.reset();
					return true;
				}
				if (!std::getline(file, line))
					return false;
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				return true;
			};
			const auto contains = [](const std::string& line, std::initializer_list<const char*> markers)
			{
				return std::any_of(markers.begin(), markers.end(),
					[&line](const char* marker) { return line.find(marker) != std::string::npos; });
			};
			std::vector<std::string> diagnostics;
			for (std::string line; diagnostics.size() < QuotedBuildDiagnostics && next(line);)
			{
				// clang and GCC ("file:78:5: error:"), MSVC ("file(78): error C2065:" and LNK errors), Apple's
				// and GNU's linkers, and CMake. CMake and Apple's linker state the cause on indented lines
				// after their header.
				const bool header = contains(line, { "CMake Error", "Undefined symbols for architecture", "duplicate symbol '" });
				if (!header && !contains(line, { ": error", ": fatal error", "undefined reference to" }))
					continue;
				const bool cmake = line.find("CMake Error") != std::string::npos;
				for (std::string more; header && line.size() <= QuotedDiagnosticLength && next(more);)
				{
					// A blank line may separate parts of the cause ("Cannot find source file:", blank, the file).
					const auto text = more.find_first_not_of(' ');
					if (text == std::string::npos)
						continue;
					if (text == 0)
					{
						held = std::move(more);
						break;
					}
					line += " " + more.substr(text);
				}
				// The recipe's own summary of a failure whose cause is quoted already.
				if (cmake && !diagnostics.empty() &&
					contains(line, { "Game module build failed", "Game module configuration failed" }))
					continue;
				for (const auto& prefix : roots)
					for (auto at = line.find(prefix); at != std::string::npos; at = line.find(prefix, at))
						line.erase(at, prefix.size());
				if (line.size() > QuotedDiagnosticLength)
					line = line.substr(0, QuotedDiagnosticLength) + "...";
				if (std::find(diagnostics.begin(), diagnostics.end(), line) == diagnostics.end())
					diagnostics.push_back(std::move(line));
			}
			return diagnostics;
		}

		// The same files SourceSignature hashes, as reload-service inputs.
		std::vector<ReloadInput> SourceInputs(const std::vector<std::filesystem::path>& folders)
		{
			std::vector<ReloadInput> inputs;
			for (const auto& folder : folders)
				inputs.push_back({ folder, nullptr, IsSourceFile, true });
			return inputs;
		}

		// Wakes the game worker once the reload service settles a change; the worker rereads.
		class WakeConsumer final : public ReloadConsumer
		{
		public:
			explicit WakeConsumer(std::function<void()> wake) : m_Wake(std::move(wake)) {}
			std::string Import(const ReloadSnapshot&, ReloadImport&, std::stop_token) override { return "change notice"; }
			void Accept(const ReloadRecord&) override { m_Wake(); }
			void Discard() noexcept override {}

		private:
			std::function<void()> m_Wake;
		};

		// Content changes drive builds; timestamps alone are not a compatibility check.
		std::uint64_t SourceSignature(const std::vector<std::filesystem::path>& folders)
		{
			std::vector<std::filesystem::path> files;
			for (const auto& folder : folders)
				for (const auto& entry : std::filesystem::recursive_directory_iterator(folder))
					if (entry.is_regular_file() && IsSourceFile(entry.path()))
						files.push_back(entry.path());
			std::sort(files.begin(), files.end());
			// In memory only, compared within one host run.
			ContentDigest signature;
			for (const auto& path : files)
			{
				const auto name = GenericPathToUtf8(path);
				const std::uint64_t content = ContentDigest::OfFile(path);
				signature.Append(std::as_bytes(std::span(name.data(), name.size() + 1)));
				signature.Append(std::as_bytes(std::span(&content, 1)));
			}
			return signature.Finish();
		}

		// One registered system of the loaded generation; Run points into its module.
		struct LoadedSystem
		{
			std::string Name;
			SystemPhase Phase = SystemPhase::Update;
			std::int32_t Order = 0;
			SystemFunction Run = nullptr;
			// Set when the system throws; a new generation (rebuild or F5) starts it again (H4).
			bool Suspended = false;
		};

		const char* PhaseName(SystemPhase phase)
		{
			switch (phase)
			{
			case SystemPhase::Control: return "Control";
			case SystemPhase::FixedUpdate: return "FixedUpdate";
			default: return "Update";
			}
		}

		// One log line per system added, removed, or moved to another phase or order (H4).
		void LogSystemChanges(const std::vector<LoadedSystem>& previous, const std::vector<LoadedSystem>& next)
		{
			const auto find = [](const std::vector<LoadedSystem>& systems, const std::string& name)
			{
				return std::find_if(systems.begin(), systems.end(), [&](const LoadedSystem& system)
				{
					return system.Name == name;
				});
			};
			const auto describe = [](const LoadedSystem& system)
			{
				return std::string(PhaseName(system.Phase)) + " order " + std::to_string(system.Order);
			};
			for (const auto& system : next)
			{
				const auto old = find(previous, system.Name);
				if (old == previous.end())
					Log(LogLevel::Info, "Game system added: '" + system.Name + "' in " + describe(system));
				else if (old->Phase != system.Phase || old->Order != system.Order)
					Log(LogLevel::Info, "Game system moved: '" + system.Name + "' from " + describe(*old) +
						" to " + describe(system));
			}
			for (const auto& system : previous)
				if (find(next, system.Name) == next.end())
					Log(LogLevel::Info, "Game system removed: '" + system.Name + "'");
		}

		// Points of one automatic reload, for the summary line and RAVEN_RELOAD_TRACE (H5).
		struct BuildTrace
		{
			ReloadTrace::Time Observed{};
			ReloadTrace::Time BuildStarted{};
			ReloadTrace::Time BuildFinished{};
			ReloadTrace::Time Offered{};
		};

		struct LoadedGame
		{
			void* Library = nullptr;
			std::filesystem::path Copy;
			// Sorted by phase, then order. Cleared before the library unloads.
			std::vector<LoadedSystem> Systems;
			struct Preview
			{
				std::string Name;
				PreviewFunction Run = nullptr;
				bool Failed = false;
			};
			std::vector<Preview> Previews;
			// The component types this generation declared, so the next one can say which it dropped.
			std::vector<std::uint64_t> Components;
			~LoadedGame()
			{
				Systems.clear();
				Previews.clear();
				Platform::UnloadGameLibrary(Library);
				std::error_code ignored;
				if (!Copy.empty())
				{
					std::filesystem::remove(Copy, ignored);
					std::filesystem::remove(Copy.parent_path(), ignored); // Only if empty.
				}
			}
		};

		// A module copied and loaded but not yet registered. The build worker prepares what it offers,
		// so the frame that activates it only checks and registers it: the first load of a new file
		// takes about 180 ms on macOS (docs/MacOSBuild.md).
		struct PreparedGame
		{
			FileStamp File{};
			std::unique_ptr<LoadedGame> Game;
			bool OnWorker = false;
			ReloadTrace::Time Started{};
			ReloadTrace::Time Stamped{};
			ReloadTrace::Time Copied{};
			ReloadTrace::Time Loaded{};
		};

		// The message of the exception being handled.
		std::string CurrentError()
		{
			try
			{
				throw;
			}
			catch (const std::exception& error)
			{
				return error.what();
			}
			catch (...)
			{
				return "Game module activation failed";
			}
		}
	}

	struct GameModule::Impl
	{
		struct WatchEvent
		{
			std::optional<FileStamp> File;
			std::string Error;
			std::uint64_t Revision = 0;
			BuildTrace Trace{};
			// An offer's module, loaded by the worker; empty when it failed (Error) or was already active.
			std::optional<PreparedGame> Prepared;
		};

		GameInstance* Game = nullptr;
		std::filesystem::path Path;
		// GameBuild::BuildRoot/<Name> for the module <Name>.dll, and the folders it watches.
		std::filesystem::path BuildDirectory;
		std::vector<std::filesystem::path> Watched;
		std::unique_ptr<LoadedGame> Active;
		// Keyed by system name, so timing accumulates across compatible reloads.
		std::map<std::string, GameSystemStats, std::less<>> Stats;
		// Host copies of the active generation's input declarations (docs/GameServicesDesign.md, FD-29).
		std::vector<RegisteredInputContext> InputContexts;
		std::vector<RegisteredAction> InputActions;
		std::uint64_t Generation = 0;
		std::string Error;
		bool AutoBuild = false;
		// The active module's stamp. Written on the main thread under EventMutex, so the build worker
		// can read it there.
		FileStamp AttemptedFile{};
		std::atomic<bool> Building{ false };
		std::mutex EventMutex;
		std::optional<WatchEvent> Pending;
		std::atomic<bool> HasEvent{ false };
		std::atomic<std::uint64_t> SourceRevision{ 0 };
		std::jthread Worker; // Joins before the state it uses is destroyed.

		// One log line, and one warning-panel row, per line of the message: a failed build's message
		// lists its first diagnostics.
		void Report(const std::string& error)
		{
			if (Error != error)
				for (std::size_t start = 0; start <= error.size();)
				{
					const auto end = std::min(error.find('\n', start), error.size());
					Log(LogLevel::Warning, error.substr(start, end - start));
					start = end + 1;
				}
			Error = error;
		}

		// A replaced or discarded event may hold a loaded module; it unloads after the lock is released.
		void Publish(WatchEvent event)
		{
			std::optional<WatchEvent> replaced(std::move(event));
			const std::scoped_lock lock(EventMutex);
			Pending.swap(replaced);
			HasEvent.store(true, std::memory_order_release);
		}

		void DiscardCandidate()
		{
			std::optional<WatchEvent> discarded;
			const std::scoped_lock lock(EventMutex);
			if (Pending && Pending->File)
			{
				Pending.swap(discarded);
				HasEvent.store(false, std::memory_order_release);
			}
		}

		bool IsActive(const FileStamp& file)
		{
			const std::scoped_lock lock(EventMutex);
			return file == AttemptedFile;
		}

		std::optional<WatchEvent> TakeEvent()
		{
			if (!HasEvent.load(std::memory_order_acquire))
				return {};
			const std::scoped_lock lock(EventMutex);
			HasEvent.store(false, std::memory_order_release);
			return std::exchange(Pending, std::nullopt);
		}

		// Stamps, copies and loads the module; nothing if it no longer matches `expected`. Reads only
		// Path and AutoBuild, so the build worker can run it.
		std::optional<PreparedGame> Prepare(std::optional<FileStamp> expected) const;
		// F5 and startup: prepared and registered here.
		bool Activate();
		// The build worker's offer, normally prepared there.
		bool Activate(WatchEvent& offer);
		// Checks the contract and registers the systems; throws, leaving the active module, on failure.
		bool Register(PreparedGame& prepared, const WatchEvent* offer = nullptr);
		// Checks the candidate's contract and fills `table` from its RavenRegisterSystems; throws on failure.
		static void LoadTable(LoadedGame& candidate, SystemTable& table);
		// The H7 summary line, and the per-stage trace when reload tracing is on.
		void ReportActivation(const PreparedGame& prepared, const BuildTrace& trace, ReloadTrace::Time registerStarted,
			std::span<const std::string> dropped) const;

		// The build worker's state (CQ-CORE-02). These are independent facts, not one exclusive state:
		// a build can run while a rebuild is already pending. The transitions:
		//   - A new source signature sets RebuildPending and discards a candidate already offered
		//     (ObserveSource).
		//   - With no build running, RebuildPending and a known signature, a build starts and clears
		//     RebuildPending (StartBuild).
		//   - A finished build re-reads the signature (OnBuildFinished). It is superseded when
		//     RebuildPending was set or the sources differ from the ones it built; RebuildPending then
		//     stays set, so the next build starts. Otherwise exit code 0 offers the module, and a
		//     failure is reported and waits for the next source change.
		//   - A new build stamp, from a manual build that passed verification, is offered when no build
		//     runs and none is pending (OfferStamp). F5 activates directly and needs none of this.
		struct WatchState
		{
			using BuildProcess = std::unique_ptr<Platform::BuildProcess, decltype(&Platform::DestroyBuildProcess)>;
			std::filesystem::path Directory;
			BuildProcess Build{ nullptr, &Platform::DestroyBuildProcess };
			// The build stamp's subscription, paused while a build links.
			ReloadSubscription* Output = nullptr;
			bool RebuildPending = false;
			std::optional<std::uint64_t> ObservedSource;
			// The signature the running or last build started from.
			std::uint64_t BuiltSource = 0;
			FileStamp PublishedFile{};
			std::uint64_t PublishedRevision = 0;
			BuildTrace Trace;
			std::string LastError;
		};
		void ReportBuild(WatchState& state, const std::string& error);
		void ObserveSource(WatchState& state, std::uint64_t signature);
		void Offer(WatchState& state, FileStamp file, bool successfulBuild = false);
		void OnBuildFinished(WatchState& state, int exitCode);
		void StartBuild(WatchState& state);
		void OfferStamp(WatchState& state);
		void Watch(std::stop_token stop, FileStamp initial);
		void RunPhase(SystemPhase phase, SystemContext& context);
	};

	void SystemTable::Add(const SystemDesc& system)
	{
		m_Systems.push_back(system);
	}

	void SystemTable::Preview(const PreviewDesc& preview)
	{
		m_Previews.push_back(preview);
	}

	namespace
	{
		// The image whose RavenRegisterSystems is running, so its component declarations can be
		// checked against it; null outside an activation (tests build tables directly).
		thread_local void* RegisteringImage = nullptr;
	}

	void SystemTable::AddComponent(const ECS::ComponentInfo& info, std::span<const std::byte> defaults)
	{
		// The module's ComponentTraits<T>::Info must be its own. Where a loader binds inline statics
		// across images (GCC's unique symbols on ELF), it could be an earlier generation's, and the
		// host would then read old layouts as the new ones (AA2-HR-02).
		if (RegisteringImage && !Platform::ImageContains(RegisteringImage, &info))
			throw std::logic_error("Component " + std::string(info.Name) + " declares a ComponentInfo from another "
				"loaded image; build the game with hidden visibility (docs/EngineModules.md, module contract)");
		m_Components.push_back(ECS::MakeComponentSchema(info, defaults));
	}

	namespace
	{
		// Copies names out of the module and rejects an unusable table before activation.
		std::vector<LoadedSystem> LoadSystems(const SystemTable& table)
		{
			std::vector<LoadedSystem> systems;
			std::set<std::string, std::less<>> names;
			for (const auto& system : table.GetSystems())
			{
				if (!system.Name || !*system.Name || !system.Run)
					throw std::runtime_error("Game DLL registered a system without a name or function");
				if (system.Phase != SystemPhase::Control && system.Phase != SystemPhase::FixedUpdate &&
					system.Phase != SystemPhase::Update)
					throw std::runtime_error(std::string("Game system has an unknown phase: ") + system.Name);
				if (!names.emplace(system.Name).second)
					throw std::runtime_error(std::string("Game DLL registered a system twice: ") + system.Name);
				systems.push_back({ system.Name, system.Phase, system.Order, system.Run });
			}
			std::stable_sort(systems.begin(), systems.end(), [](const LoadedSystem& left, const LoadedSystem& right)
			{
				return left.Phase != right.Phase ? left.Phase < right.Phase : left.Order < right.Order;
			});
			return systems;
		}

		// Every declared component must be new, unchanged, or migratable by field name
		// (docs/HotReloadDesign.md, H6), so retained values stay valid.
		void CheckComponents(const SystemTable& table, const ECS::Registry& registry)
		{
			std::set<std::uint64_t> ids;
			for (const auto& schema : table.GetComponents())
				if (!ids.insert(schema.Id).second)
					throw std::runtime_error("Game DLL declared a component twice: " + schema.Name);
			if (const auto error = registry.CheckMigration(table.GetComponents()); !error.empty())
				throw std::runtime_error(error + "; existing game remains active");
		}

		std::string Describe(const ECS::ComponentMigration& migration)
		{
			std::string text = "Migrated " + migration.Name + " (" + std::to_string(migration.Elements) + " values)";
			const auto list = [&text](const char* label, const std::vector<std::string>& names)
			{
				if (names.empty())
					return;
				text += std::string("; ") + label;
				for (std::size_t index = 0; index < names.size(); ++index)
					text += (index ? ", " : " ") + names[index];
			};
			list("added", migration.Added);
			list("removed", migration.Removed);
			list("renamed", migration.Renamed);
			return text;
		}

		// Warns once for each component type the previous generation declared that the new one
		// neither declares nor names as an old name while values of it remain, and returns their
		// names. The values stay in the registry, unused; a type renamed without
		// RAVEN_COMPONENT_ALIASES looks exactly like this, and adding the alias moves them on the
		// next reload (Registry::Migrate).
		std::vector<std::string> ReportDroppedComponents(std::span<const std::uint64_t> previous,
			std::span<const ECS::ComponentSchema> next, const ECS::Registry& registry)
		{
			std::vector<std::string> dropped;
			for (const auto id : previous)
			{
				const auto* schema = registry.FindSchema(id);
				if (!schema)
					continue;
				const bool kept = std::any_of(next.begin(), next.end(), [&](const ECS::ComponentSchema& declared)
				{
					return declared.Id == id ||
						std::find(declared.OldNames.begin(), declared.OldNames.end(), schema->Name) != declared.OldNames.end();
				});
				const auto values = registry.CountComponents(id);
				if (kept || values == 0)
					continue;
				Log(LogLevel::Warning, "Component " + schema->Name + " is no longer declared; " +
					std::to_string(values) + " values are kept but unused. If it was renamed, add "
					"RAVEN_COMPONENT_ALIASES(\"" + schema->Name + "\") to the new type while it holds no values and "
					"nothing subscribes to it, and they move on the next reload; otherwise save, add the alias and restart "
					"the host");
				dropped.push_back(schema->Name);
			}
			return dropped;
		}
	}

	void GameModule::Impl::RunPhase(SystemPhase phase, SystemContext& context)
	{
		for (auto& system : Active->Systems)
		{
			if (system.Phase != phase || system.Suspended)
				continue;
			const auto start = Clock::now();
			std::string failure;
			try
			{
				system.Run(context);
			}
			catch (const std::exception& error)
			{
				failure = error.what();
			}
			catch (...)
			{
				failure = "unknown exception";
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
			auto stats = Stats.find(system.Name);
			if (stats == Stats.end())
				stats = Stats.emplace(system.Name, GameSystemStats{ system.Name, system.Phase }).first;
			++stats->second.Calls;
			stats->second.Nanoseconds += static_cast<std::uint64_t>(elapsed);
			stats->second.Phase = system.Phase;
			if (!failure.empty())
			{
				// One line, then skip it: calling it again would repeat a partial update every frame.
				// What the failing call already wrote stays in the world.
				system.Suspended = true;
				stats->second.Suspended = true;
				Log(LogLevel::Error, "Game system '" + system.Name + "' failed: " + failure +
					". Suspended until the next module reload.");
			}
		}
	}

	std::optional<PreparedGame> GameModule::Impl::Prepare(std::optional<FileStamp> expected) const
	{
		PreparedGame prepared;
		prepared.Started = ReloadTrace::Now();
		// The build worker's offer was stamped when it was published: an unchanged size and write time keep
		// that digest, so the file is read once here only to check the copy (CQ2-X-06 step 1).
		if (expected)
		{
			if (!HasStampMetadata(Path, *expected))
				return std::nullopt;
			prepared.File = *expected;
		}
		else
			prepared.File = Stamp(Path);
		prepared.Game = std::make_unique<LoadedGame>();
		prepared.Stamped = ReloadTrace::Now();
		if (AutoBuild)
		{
			// The build output is never loaded, so the linker can replace it at any time.
			// create_directory reserves a unique directory across hosts and processes.
			std::filesystem::path directory;
			do
			{
				directory = Path.parent_path() / (".raven-game-" + std::to_string(++NextCopy));
			} while (!std::filesystem::create_directory(directory));
			prepared.Game->Copy = directory / Path.filename();
			std::filesystem::copy_file(Path, prepared.Game->Copy);
			if (!HasStampMetadata(Path, prepared.File) || ContentDigest::OfFile(prepared.Game->Copy) != prepared.File.Digest)
				throw std::runtime_error("Game DLL changed during copy; retry reload");
		}
		prepared.Copied = ReloadTrace::Now();
		// Without automatic builds (players, --no-watch) nothing replaces the module, so it loads
		// in place: no copy, and a read-only install folder works (AA2-HR-05).
		prepared.Game->Library = Platform::LoadGameLibrary(prepared.Game->Copy.empty() ? Path : prepared.Game->Copy);
		prepared.Loaded = ReloadTrace::Now();
		return prepared;
	}

	bool GameModule::Impl::Activate()
	{
		try
		{
			auto prepared = Prepare({});
			return Register(*prepared);
		}
		catch (...)
		{
			Report(CurrentError());
			return false;
		}
	}

	bool GameModule::Impl::Activate(WatchEvent& offer)
	{
		if (*offer.File == AttemptedFile || SourceRevision.load() != offer.Revision)
			return false;
		if (!offer.Error.empty())
		{
			Report(offer.Error);
			return false;
		}
		try
		{
			// Not loaded by the worker: it was the active module when the worker looked (F5 has changed
			// that since), or the file changed after its stamp, which Prepare rejects.
			if (!offer.Prepared)
				offer.Prepared = Prepare(offer.File);
			return offer.Prepared && Register(*offer.Prepared, &offer);
		}
		catch (...)
		{
			Report(CurrentError());
			return false;
		}
	}

	void GameModule::Impl::LoadTable(LoadedGame& candidate, SystemTable& table)
	{
		const auto contract = reinterpret_cast<GetGameContractFunction>(
			Platform::FindGameEntryPoint(candidate.Library, GameContractEntryPoint));
		const char* value = contract();
		if (!value || std::string_view(value) != GameBuild::Contract)
			throw std::runtime_error("Game contract changed: rebuild and restart the host; existing game remains active");
		const auto registerSystems = reinterpret_cast<RegisterSystemsFunction>(
			Platform::FindGameEntryPoint(candidate.Library, RegisterSystemsEntryPoint));
		// Translate a module exception while the candidate is still loaded: unwinding past
		// `candidate` unloads it, and the exception's what() and destructor live in its image.
		try
		{
			struct Registering
			{
				explicit Registering(void* image) noexcept { RegisteringImage = image; }
				~Registering() { RegisteringImage = nullptr; }
			} registering(candidate.Library);
			registerSystems(table);
		}
		catch (const std::exception& error)
		{
			throw std::runtime_error(std::string("Game system registration failed: ") + error.what());
		}
		catch (...)
		{
			throw std::runtime_error("Game system registration threw a non-standard exception");
		}
		candidate.Systems = LoadSystems(table);
		for (const auto& preview : table.GetPreviews())
		{
			if (!preview.Name || !*preview.Name || !preview.Run)
				throw std::runtime_error("Game DLL registered a UI preview without a name or function");
			candidate.Previews.push_back({ preview.Name, preview.Run });
		}
		if (candidate.Systems.empty())
			throw std::runtime_error("Game DLL registered no systems");
	}

	bool GameModule::Impl::Register(PreparedGame& prepared, const WatchEvent* offer)
	{
		const auto registerStarted = ReloadTrace::Now();
		auto& candidate = prepared.Game;
		SystemTable table;
		LoadTable(*candidate, table);
		auto& registry = Game->GetRegistry();
		CheckComponents(table, registry);
		if (offer && SourceRevision.load() != offer->Revision)
			return false;
		for (const auto& migration : registry.Migrate(table.GetComponents()))
			Log(LogLevel::Info, Describe(migration));
		for (const auto& schema : table.GetComponents())
			registry.RegisterSchema(schema);
		for (const auto& schema : table.GetComponents())
			candidate->Components.push_back(schema.Id);
		std::vector<std::string> dropped;
		if (Active)
		{
			LogSystemChanges(Active->Systems, candidate->Systems);
			dropped = ReportDroppedComponents(Active->Components, table.GetComponents(), registry);
		}
		// A new generation starts every system again, including ones suspended before.
		for (auto& [name, stats] : Stats)
			stats.Suspended = false;
		InputContexts = table.GetInputContexts();
		InputActions = table.GetActions();
		Active.swap(candidate);
		{
			const std::scoped_lock lock(EventMutex);
			AttemptedFile = prepared.File;
		}
		++Generation;
		Error.clear();
		ReportActivation(prepared, offer ? offer->Trace : BuildTrace{}, registerStarted, dropped);
		return true;
	}

	void GameModule::Impl::ReportActivation(const PreparedGame& prepared, const BuildTrace& trace,
		ReloadTrace::Time registerStarted, std::span<const std::string> dropped) const
	{
		const auto activated = ReloadTrace::Now();
		std::string message = "Game module activated, generation " + std::to_string(Generation);
		if (const auto total = ReloadTrace::Milliseconds(trace.Observed, activated); total >= 0)
			message += ", " + std::to_string(total) + " ms after the change was seen";
		// The H7 summary's publish time: the frame thread's share of stamping, copying, loading and
		// registering.
		const auto load = ReloadTrace::Milliseconds(prepared.Started, prepared.Loaded);
		const auto registered = ReloadTrace::Milliseconds(registerStarted, activated);
		if (prepared.OnWorker)
			message += ", activation " + std::to_string(registered) + " ms, loaded on the build thread in " +
				std::to_string(load) + " ms";
		else
			message += ", activation " + std::to_string(load + registered) + " ms";
		for (std::size_t index = 0; index < dropped.size(); ++index)
			message += (index ? ", " : "; no longer declared: ") + dropped[index];
		Log(LogLevel::Info, message);
		if (ReloadTrace::Enabled())
		{
			Log(LogLevel::Info, "Reload trace game: " +
				ReloadTrace::Span("wait", trace.Observed, trace.BuildStarted) + ", " +
				ReloadTrace::Span("build", trace.BuildStarted, trace.BuildFinished) + ", " +
				ReloadTrace::Span("offer", trace.BuildFinished, prepared.Started) + ", " +
				ReloadTrace::Span("stamp", prepared.Started, prepared.Stamped) + ", " +
				ReloadTrace::Span("copy", prepared.Stamped, prepared.Copied) + ", " +
				ReloadTrace::Span("load", prepared.Copied, prepared.Loaded) + ", " +
				ReloadTrace::Span("handoff", trace.Offered, registerStarted) + ", " +
				ReloadTrace::Span("register", registerStarted, activated) + " ms");
		}
	}

	void GameModule::Impl::ReportBuild(WatchState& state, const std::string& error)
	{
		if (state.LastError != error)
		{
			state.LastError = error;
			Publish({ {}, error });
		}
	}

	void GameModule::Impl::ObserveSource(WatchState& state, std::uint64_t signature)
	{
		if (state.ObservedSource == signature)
			return;
		// The first observation is startup, not an edit.
		state.Trace = {};
		if (state.ObservedSource)
			state.Trace.Observed = ReloadTrace::Now();
		state.ObservedSource = signature;
		++SourceRevision;
		state.RebuildPending = true;
		DiscardCandidate();
	}

	void GameModule::Impl::Offer(WatchState& state, FileStamp file, bool successfulBuild)
	{
		const auto revision = SourceRevision.load();
		if (state.PublishedFile != file || state.PublishedRevision != revision)
		{
			state.PublishedFile = file;
			state.PublishedRevision = revision;
			state.LastError.clear();
			WatchEvent offer{ file, {}, revision, std::exchange(state.Trace, {}) };
			// Copied and loaded here, so the frame that activates it only checks and registers it.
			// The module's static initializers therefore run on this thread (docs/EngineModules.md).
			if (!IsActive(file))
			{
				try
				{
					offer.Prepared = Prepare(file);
					if (offer.Prepared)
						offer.Prepared->OnWorker = true;
				}
				catch (...)
				{
					offer.Error = CurrentError();
				}
			}
			offer.Trace.Offered = ReloadTrace::Now();
			Publish(std::move(offer));
		}
		else if (successfulBuild && !state.LastError.empty())
		{
			state.LastError.clear();
			Publish({});
		}
	}

	void GameModule::Impl::OnBuildFinished(WatchState& state, int exitCode)
	{
		state.Build.reset();
		Building.store(false);
		state.Output->SetPaused(false);
		state.Trace.BuildFinished = ReloadTrace::Now();
		if (exitCode != 0)
		{
			// The first errors go on lines of their own, so the warning panel shows the cause.
			const auto log = state.Directory / "AutoBuild.log";
			std::string error = "Game build failed; keeping active code. See " + PathToUtf8(log);
			for (const auto& diagnostic : ReadBuildDiagnostics(log))
				error += "\n" + diagnostic;
			ReportBuild(state, error);
		}
		// Recheck the build's inputs directly; the service may not have settled an edit yet.
		const bool superseded = state.RebuildPending;
		state.RebuildPending = true;
		const auto signature = SourceSignature(Watched);
		ObserveSource(state, signature);
		if (!superseded && signature == state.BuiltSource)
		{
			if (exitCode == 0)
				Offer(state, Stamp(Path), true);
			state.RebuildPending = false;
		}
	}

	void GameModule::Impl::StartBuild(WatchState& state)
	{
		state.Build.reset(Platform::StartBuildProcess(GameBuild::Cmake,
			{ "-P", PathToUtf8(state.Directory / "BuildGame.cmake") }, state.Directory / "AutoBuild.log"));
		// The linker needs the DLL unopened, so the service must not read it meanwhile.
		// Linking starts long after this, past any read already in progress.
		state.Output->SetPaused(true);
		Building.store(true);
		state.Trace.BuildStarted = ReloadTrace::Now();
		state.BuiltSource = *state.ObservedSource;
		state.RebuildPending = false;
		DiscardCandidate();
		Log(LogLevel::Info, "Building game module in background");
	}

	void GameModule::Impl::OfferStamp(WatchState& state)
	{
		// A new stamp is a build that passed verification, so an earlier failure no longer applies.
		if (!state.Build && !state.RebuildPending)
			Offer(state, Stamp(Path));
	}

	void GameModule::Impl::Watch(std::stop_token stop, FileStamp initial)
	{
		using namespace std::chrono_literals;
		// Declared first, so the build process outlives the subscriptions below, as before.
		WatchState state;
		state.Directory = BuildDirectory;
		state.PublishedFile = initial;
		state.RebuildPending = AutoBuild;

		// The shared reload service settles source and DLL changes (docs/HotReloadDesign.md, H1).
		// This worker starts and polls the build process, and loads each module it offers.
		std::mutex wakeMutex;
		std::condition_variable_any wakeup;
		bool sourcesSettled = false;
		bool outputSettled = false;
		const auto wake = [&](bool& flag)
		{
			{
				const std::scoped_lock lock(wakeMutex);
				flag = true;
			}
			wakeup.notify_all();
		};
		WakeConsumer sources([&] { wake(sourcesSettled); });
		WakeConsumer output([&] { wake(outputSettled); });
		// Declared after their consumers, so they are destroyed first.
		std::unique_ptr<ReloadSubscription> sourceWatch;
		ReloadOptions sourceOptions{ "game sources", ImporterVersion::GameSources };
		if (AutoBuild)
			sourceWatch = ReloadService::Subscribe(SourceInputs(Watched), sources, sourceOptions);
		// The build's input stamp, not the DLL: every build that passes verification writes it last
		// (BuildGame.cmake.in), so a manual build is offered only once its DLL and PDB are complete,
		// and the service never opens the DLL while the linker writes it (AA2-HR-03).
		auto outputWatch = ReloadService::Subscribe({ ReloadInput{ state.Directory / "BuildInputs.sha256" } }, output,
			{ "game build stamp", ImporterVersion::GameSources });
		state.Output = outputWatch.get();
		bool checkSources = AutoBuild;
		bool checkOutput = false;

		while (!stop.stop_requested())
		{
			try
			{
				int exitCode = 0;
				if (state.Build && Platform::PollBuildProcess(*state.Build, exitCode))
					OnBuildFinished(state, exitCode);
				if (checkSources)
				{
					checkSources = false;
					ObserveSource(state, SourceSignature(Watched));
				}
				// The service already waited for the sources to settle, so the build starts at once.
				if (!state.Build && state.RebuildPending && state.ObservedSource)
					StartBuild(state);
				if (checkOutput)
				{
					checkOutput = false;
					OfferStamp(state);
				}
			}
			catch (const std::exception& error)
			{
				ReportBuild(state, error.what());
			}
			std::unique_lock lock(wakeMutex);
			const auto settled = [&] { return sourcesSettled || outputSettled; };
			if (state.Build)
				wakeup.wait_for(lock, stop, 40ms, settled);
			else
				wakeup.wait(lock, stop, settled);
			checkSources |= std::exchange(sourcesSettled, false);
			checkOutput |= std::exchange(outputSettled, false);
		}
	}

	GameModule::GameModule(GameInstance& game, const std::filesystem::path& path, bool autoBuild)
		: m_Impl(std::make_unique<Impl>())
	{
		if (!GameBuild::Enabled)
			throw std::runtime_error("Game modules are disabled or unsupported in this build");
		if constexpr (!Platform::Capabilities.GameModuleReload)
			throw std::runtime_error(std::string("Game modules are not implemented on ") + Platform::Capabilities.Name + " yet");
		m_Impl->Game = &game;
		m_Impl->Path = std::filesystem::absolute(path);
		m_Impl->AutoBuild = autoBuild;
		m_Impl->BuildDirectory = std::filesystem::path(GameBuild::BuildRoot) / m_Impl->Path.stem();
		if (autoBuild)
		{
			// Copies left by hosts that did not exit cleanly. A copy still loaded by another host is
			// locked, so its removal fails harmlessly (AA2-HR-05).
			std::error_code ignored;
			for (const auto& entry : std::filesystem::directory_iterator(m_Impl->Path.parent_path(), ignored))
				if (entry.is_directory(ignored) && PathToUtf8(entry.path().filename()).starts_with(".raven-game-"))
					std::filesystem::remove_all(entry.path(), ignored);
			if (!std::filesystem::is_regular_file(m_Impl->BuildDirectory / "BuildGame.cmake"))
				throw std::invalid_argument("Automatic builds need a game root this build configured: " +
					PathToUtf8(m_Impl->Path.stem()));
			m_Impl->Watched = WatchedFolders(m_Impl->BuildDirectory);
		}
		if (!Reload())
			throw std::runtime_error(m_Impl->Error);
	}

	GameModule::~GameModule() = default;

	bool GameModule::Reload()
	{
		// F5 during a build would race the linker; the build's own offer activates the result.
		if (m_Impl->Building.load())
		{
			Log(LogLevel::Info, "Game build in progress; the new module activates when it finishes");
			return false;
		}
		return m_Impl->Activate();
	}

	void GameModule::Poll()
	{
		auto& state = *m_Impl;
		if (!state.Worker.joinable())
		{
			state.Worker = std::jthread([&state, initial = state.AttemptedFile](std::stop_token stop)
			{
				state.Watch(stop, initial);
			});
		}
		if (auto event = state.TakeEvent())
		{
			if (event->File)
			{
				if (*event->File == state.AttemptedFile && event->Revision == state.SourceRevision.load())
					state.Error.clear();
				else
					state.Activate(*event);
			}
			else if (event->Error.empty())
				state.Error.clear();
			else
				state.Report(event->Error);
		}
	}

	void GameModule::Control(SystemContext& context)
	{
		m_Impl->RunPhase(SystemPhase::Control, context);
	}

	void GameModule::FixedUpdate(SystemContext& context)
	{
		m_Impl->RunPhase(SystemPhase::FixedUpdate, context);
	}

	void GameModule::Update(SystemContext& context)
	{
		m_Impl->RunPhase(SystemPhase::Update, context);
	}

	std::vector<std::string> GameModule::GetPreviewNames() const
	{
		std::vector<std::string> names;
		if (m_Impl->Active)
			for (const auto& preview : m_Impl->Active->Previews)
				names.push_back(preview.Name);
		return names;
	}

	void GameModule::RunPreview(std::size_t index, UI::Ui& ui)
	{
		if (!m_Impl->Active || index >= m_Impl->Active->Previews.size())
			return;
		auto& preview = m_Impl->Active->Previews[index];
		if (preview.Failed)
			return;
		try
		{
			preview.Run(ui);
		}
		catch (const std::exception& error)
		{
			preview.Failed = true;
			Log(LogLevel::Error, "UI preview '" + preview.Name + "' failed: " + error.what() + ". Skipped until the next module reload.");
		}
		catch (...)
		{
			preview.Failed = true;
			Log(LogLevel::Error, "UI preview '" + preview.Name + "' failed. Skipped until the next module reload.");
		}
	}

	std::vector<GameSystemStats> GameModule::GetSystemStats() const
	{
		std::vector<GameSystemStats> stats;
		for (const auto& [name, value] : m_Impl->Stats)
			stats.push_back(value);
		return stats;
	}

	std::uint64_t GameModule::GetGeneration() const noexcept { return m_Impl->Generation; }
	std::vector<RegisteredInputContext> GameModule::GetInputContexts() const { return m_Impl->InputContexts; }
	std::vector<RegisteredAction> GameModule::GetInputActions() const { return m_Impl->InputActions; }
	bool GameModule::IsBuilding() const noexcept { return m_Impl->Building.load(); }
}
