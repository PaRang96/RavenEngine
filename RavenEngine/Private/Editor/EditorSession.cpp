#include "Editor/EditorSession.hpp"

#include "Core/GameSession.hpp"
#include "Physics/PhysicsWorld.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <stdexcept>
#include <utility>

namespace Raven
{
	namespace
	{
		// The check lets the edited world draw a few frames before it plays.
		constexpr std::uint64_t CheckWarmupFrames = 30;

		double MillisecondsSince(std::chrono::steady_clock::time_point start)
		{
			return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		}

		std::string SceneName(GameSession& session)
		{
			return PathToUtf8(session.GetSession().GetActiveDescription().SourcePath.filename());
		}

		// A recovery copy's age, for its offer.
		std::string Age(RecoveryStore::Clock::time_point time)
		{
			const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(RecoveryStore::Clock::now() - time).count();
			if (minutes < 1)
				return "less than a minute ago";
			if (minutes < 120)
				return std::format("{} minute{} ago", minutes, minutes == 1 ? "" : "s");
			if (minutes < 48 * 60)
				return std::format("{} hours ago", minutes / 60);
			return std::format("{} days ago", minutes / (24 * 60));
		}

		// Scene files are read with the scene session's limit.
		std::vector<std::byte> ReadSceneBytes(const std::filesystem::path& path)
		{
			return Files::ReadBinary(path, std::size_t{ 1 } << 30);
		}

		// The component types whose sections differ between two captures, by type name.
		std::vector<std::string> DifferingSections(const SceneFile& left, const SceneFile& right)
		{
			std::map<std::string, std::pair<const SceneFile::Component*, const SceneFile::Component*>> sections;
			for (const auto& component : left.Components)
				sections[component.Type].first = &component;
			for (const auto& component : right.Components)
				sections[component.Type].second = &component;
			std::vector<std::string> differing;
			for (const auto& [type, pair] : sections)
				if (!pair.first || !pair.second || pair.first->Fields != pair.second->Fields ||
					pair.first->Entities != pair.second->Entities || pair.first->Values != pair.second->Values)
					differing.push_back(type);
			if (left.Entities.size() != right.Entities.size())
				differing.push_back("(entities)");
			return differing;
		}
	}

	EditorSession::EditorSession(GameSession& session, GameInstance& edit, PhysicsWorld& physics, std::uint32_t checkFrames)
		: m_Session(session), m_Edit(edit), m_Physics(physics)
	{
		m_Check.Frames = checkFrames;
		// Editing: game phases stop, and the session draws the edited world.
		m_Session.SetPlayWorld(nullptr);
		SyncHistory();
		Log(LogLevel::Info, "Editing '" + SceneName(m_Session) + "'; F8 plays a copy of it, Ctrl+F8 stops");
	}

	EditorSession::~EditorSession()
	{
		KeepEditsOnExit();
		if (!m_Play)
			return;
		try
		{
			// The physics world and the session let go of the play world before it dies.
			m_Physics.Clear();
			m_Session.SetPlayWorld(nullptr);
		}
		catch (...)
		{
		}
	}

	void EditorSession::KeepEditsOnExit() noexcept
	{
		try
		{
			KeepUnsavedEdits();
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, std::string("Cannot keep the unsaved edits in a recovery copy: ") + error.what());
		}
	}

	void EditorSession::KeepUnsavedEdits()
	{
		// A save or copy still writing finishes, and says so; a drag held open ends as its own step, as for a save.
		if (const auto result = m_Writer.Finish())
			FinishWrite(*result);
		SyncHistory();
		m_History.Commit();
		if (!m_History.IsDirty())
			return;
		const auto name = SceneName(m_Session);
		if (!m_Recovery.IsEnabled())
		{
			Log(LogLevel::Warning, std::format("Closing drops the unsaved edits of '{}': there is no folder for recovery copies",
				name));
			return;
		}
		const auto point = m_History.GetSavePoint();
		if (m_CopiedPoint != point)
		{
			WriteRecoveryCopy(CaptureScene(m_Session.GetEditScene()));
			if (const auto result = m_Writer.Finish())
				FinishWrite(*result);
		}
		// A copy that failed was reported.
		if (m_CopiedPoint == point)
			Log(LogLevel::Info, std::format("Closing with unsaved edits; the next start of the editor on '{}' offers them", name));
	}

	bool EditorSession::Prepare(DeveloperRequests& requests)
	{
		SyncHistory();
		UpdateSaving();
		const bool switched = SwitchWorld(requests);
		if ((requests.RestartScene || requests.NextScene) && !m_Play && m_History.IsDirty())
		{
			Log(LogLevel::Warning, std::format("'{}' has unsaved edits, so the scene was not {}. Save them ({}) or undo them first",
				SceneName(m_Session), requests.NextScene ? "changed" : "restarted", m_Commands.DescribeKeys("File.Save")));
			requests.RestartScene = false;
			requests.NextScene = false;
		}
		return switched;
	}

	bool EditorSession::SwitchWorld(DeveloperRequests& requests)
	{
		if (std::exchange(m_RecoverRequested, false) && !m_Play && Recover())
			return true;
		if (m_PlayStarted)
			Log(LogLevel::Info, std::format("First played frame {:.1f} ms after Play", MillisecondsSince(*std::exchange(m_PlayStarted,
				std::nullopt))));
		bool play = requests.RestartPlay || (!m_Play && requests.TogglePlay);
		bool stop = m_Play && (requests.StopPlay || m_StopRequested);
		// While editing, F8 is Play; while playing it pauses and resumes, which the game session does.
		if (!m_Play)
			requests.TogglePlay = false;
		requests.RestartPlay = false;
		requests.StopPlay = false;
		m_StopRequested = false;
		if (m_Check.Frames != 0 && !m_Check.Done)
		{
			++m_Check.Frame;
			if (!m_Play && m_Check.Before.empty() && m_Check.Frame >= CheckWarmupFrames)
				play = true;
			else if (m_Play && ++m_Check.PlayedFrames >= m_Check.Frames)
				stop = true;
		}
		if (stop)
		{
			Stop();
			return true;
		}
		if (!play)
			return false;
		try
		{
			Play();
			return true;
		}
		catch (const std::exception& error)
		{
			// A broken asset or a full registry: the edited world stays as it is.
			Log(LogLevel::Error, std::string("Cannot play; editing continues: ") + error.what());
			if (m_Check.Frames != 0)
			{
				m_Check.Mismatch = std::string("Play failed: ") + error.what();
				m_Check.Done = true;
			}
			return false;
		}
	}

	void EditorSession::SyncHistory()
	{
		auto& scene = m_Session.GetEditScene();
		if (m_History.GetScene() == &scene && m_HistorySceneId == scene.GetSceneId())
			return;
		// While there are unsaved edits a reload waits (UpdateSaving) and a scene switch is refused (Prepare), so losing
		// some here is the user's choice; anything else that replaced the scene says so.
		const bool chosen = std::exchange(m_ReplaceChosen, false);
		if (m_History.GetScene() && m_History.IsDirty() && !chosen)
			Log(LogLevel::Warning, "The edited scene was replaced; the unsaved edits and their undo history are gone");
		m_History.Reset(scene, m_Edit.GetRegistry());
		m_HistorySceneId = scene.GetSceneId();
		m_CopiedPoint.reset();
	}

	EditHistory& EditorSession::GetHistory()
	{
		SyncHistory();
		return m_History;
	}

	RenderWorld& EditorSession::GetRenderWorld(RenderWorld& edit) noexcept
	{
		return m_Play ? m_Play->Render : edit;
	}

	void EditorSession::Play()
	{
		const auto start = std::chrono::steady_clock::now();
		// A drag held when Play is pressed ends as a step of its own; values typed in an earlier play are dropped.
		SyncHistory();
		m_History.Commit();
		m_History.DiscardPlayEdits();
		auto world = std::make_unique<PlayWorld>();
		// The play registry starts with every schema the edit registry has: engine, game and user-data types.
		for (const auto* schema : m_Edit.GetRegistry().GetSchemas())
			world->Registry.RegisterSchema(*schema);
		const auto file = CaptureScene(m_Session.GetEditScene());
		if (m_Check.Frames != 0)
			m_Check.Before = file.Encode();
		// Assets the edited world skipped as broken are skipped here too, as at the start (FD-06).
		world->Active = m_Session.BuildScene(file, world->Registry, m_Session.GetCatalog(), true);
		const auto entities = file.Entities.size();
		// Unsaved edits get a recovery copy before the game runs (S7), from the capture Play took anyway.
		if (m_History.IsDirty() && m_CopiedPoint != m_History.GetSavePoint())
			WriteRecoveryCopy(std::move(file));
		world->Description = m_Session.GetSession().GetActiveDescription();
		// The physics world mirrors the play world only; it binds to the new one at its first step. It lets go of a
		// previous play world (Shift+F8 while playing) before that world dies below.
		m_Physics.Clear();
		auto previous = std::exchange(m_Play, std::move(world));
		m_Session.SetPlayWorld(m_Play.get());
		previous.reset();
		m_AnimationPreview.Stop();
		m_PlayStarted = start;
		Log(LogLevel::Info, std::format("Playing a copy of '{}' ({} entities, copied in {:.1f} ms); Ctrl+F8 stops, Shift+F8 "
			"plays a fresh copy", SceneName(m_Session), entities, MillisecondsSince(start)));
	}

	void EditorSession::Stop()
	{
		const auto start = std::chrono::steady_clock::now();
		m_Physics.Clear();
		m_Session.SetPlayWorld(nullptr);
		m_PlayStarted.reset();
		if (m_Check.Frames != 0 && !m_Check.Done)
		{
			const auto before = SceneFile::Decode(m_Check.Before);
			// What the game changed in its copy, to show the check compared a world that really moved.
			m_Check.ChangedByGame = DifferingSections(before, CaptureScene(*m_Play->Active)).size();
			const auto after = CaptureScene(m_Session.GetEditScene());
			if (m_Check.Reloaded)
				m_Check.Mismatch = "not compared: the game module reloaded during play and migrated the edited world";
			else if (after.Encode() != m_Check.Before)
			{
				std::string sections;
				for (const auto& type : DifferingSections(before, after))
					sections += (sections.empty() ? "" : ", ") + type;
				m_Check.Mismatch = "the edited world changed during play: " + (sections.empty() ? std::string("(file header)") :
					sections);
			}
			m_Check.Done = true;
		}
		m_Play.reset();
		Log(LogLevel::Info, std::format("Stopped playing in {:.1f} ms; editing '{}' again", MillisecondsSince(start),
			SceneName(m_Session)));
	}

	void EditorSession::SetSaving(JobSystem* workers, std::filesystem::path recoveryRoot, const EditorUserSettings& settings)
	{
		m_Writer.SetWorkers(workers);
		m_UserSettings = settings;
		// Values typed by hand into the settings file: an interval under five seconds would write every few frames.
		if (!std::isfinite(m_UserSettings.RecoveryIntervalSeconds) || m_UserSettings.RecoveryIntervalSeconds < 5.0f)
			m_UserSettings.RecoveryIntervalSeconds = 5.0f;
		m_UserSettings.RecoveryCopies = std::clamp<std::uint32_t>(m_UserSettings.RecoveryCopies, 1, 100);
		m_UserSettings.RecoveryDays = std::clamp<std::uint32_t>(m_UserSettings.RecoveryDays, 1, 3650);
		m_Recovery = RecoveryStore(std::move(recoveryRoot));
		m_RecoveryChecked.reset();
		m_Offer.reset();
		if (!m_Recovery.IsEnabled())
			return;
		try
		{
			const auto cutoff = RecoveryStore::Clock::now() - std::chrono::days(m_UserSettings.RecoveryDays);
			if (const auto removed = m_Recovery.RemoveOlderThan(cutoff); removed != 0)
				Log(LogLevel::Info, std::format("Removed {} recovery cop{} older than {} days", removed, removed == 1 ? "y" : "ies",
					m_UserSettings.RecoveryDays));
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Warning, std::string("Cannot remove old recovery copies: ") + error.what());
		}
	}

	void EditorSession::UpdateSaving()
	{
		if (const auto result = m_Writer.Take())
			FinishWrite(*result);
		CheckRecovery();
		auto& scenes = m_Session.GetSession();
		// The missing file is back, or the project named its new path: a later save asks again.
		if (std::error_code ignored; !m_MissingFile.empty() &&
			(m_MissingFile != scenes.GetActivePath() || std::filesystem::exists(m_MissingFile, ignored)))
			m_MissingFile.clear();
		const bool dirty = m_History.IsDirty();
		// An outside change to the open file waits while there are unsaved edits (section 3.7).
		scenes.SetReloadHeld(dirty);
		if (!scenes.HasHeldReload())
		{
			m_OutsideReported = false;
			// A chosen load that applied was taken by SyncHistory; one that failed leaves nothing to choose.
			m_ReplaceChosen = false;
		}
		else if (!std::exchange(m_OutsideReported, true))
			Log(LogLevel::Warning, std::format("'{}' changed on disk while it has unsaved edits, so it was not reloaded. {} keeps "
				"your edits (saving overwrites the file); {} loads the file and drops them", SceneName(m_Session),
				m_Commands.DescribeKeys("File.KeepMine"), m_Commands.DescribeKeys("File.LoadFile")));
		// A copy about every interval while there are unsaved edits, the first one an interval after they start.
		if (!m_Recovery.IsEnabled())
			return;
		const auto now = std::chrono::steady_clock::now();
		const auto interval = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
			std::chrono::duration<double>(m_UserSettings.RecoveryIntervalSeconds));
		if (!dirty)
		{
			m_NextCopy = now + interval;
			return;
		}
		if (m_Play || m_History.IsOpen() || m_Writer.IsBusy() || now < m_NextCopy || m_CopiedPoint == m_History.GetSavePoint())
			return;
		m_NextCopy = now + interval;
		WriteRecoveryCopy(CaptureScene(m_Session.GetEditScene()));
	}

	void EditorSession::CheckRecovery()
	{
		const auto& scenes = m_Session.GetSession();
		const auto scene = scenes.GetActiveDescription().Id;
		if (!m_Recovery.IsEnabled() || m_RecoveryChecked == scene)
			return;
		m_RecoveryChecked = scene;
		m_Offer.reset();
		try
		{
			auto newest = m_Recovery.FindNewest(scene);
			if (!newest)
				return;
			// The file already holds the copy (it was saved after the copy was written): nothing to recover.
			if (ReadSceneBytes(newest->Path) == ReadSceneBytes(scenes.GetActivePath()))
			{
				m_Recovery.Remove(scene);
				return;
			}
			m_Offer = std::move(newest);
			Log(LogLevel::Warning, std::format("A recovery copy of '{}' from {} has edits its file does not. {} recovers them as "
				"unsaved edits; {} discards the copy", SceneName(m_Session), Age(m_Offer->Time),
				m_Commands.DescribeKeys("File.Recover"), m_Commands.DescribeKeys("File.DiscardRecovery")));
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Warning, std::string("Cannot read the recovery copies: ") + error.what());
		}
	}

	bool EditorSession::Recover()
	{
		// A save still writing takes the offer with it. A copy of the edits this replaces has to be on disk before the
		// check below: the next start offers the newest copy only.
		if (const auto result = m_Writer.Finish())
			FinishWrite(*result);
		if (!m_Offer)
		{
			Log(LogLevel::Info, "No recovery copy is offered");
			return false;
		}
		std::vector<std::byte> bytes;
		bool newest = false;
		try
		{
			bytes = ReadSceneBytes(m_Offer->Path);
			const auto last = m_Recovery.FindNewest(m_Session.GetSession().GetActiveDescription().Id);
			newest = last && last->Path == m_Offer->Path;
		}
		catch (const std::exception& error)
		{
			Log(LogLevel::Error, std::string("Cannot read the recovery copy: ") + error.what());
			return false;
		}
		m_ReplaceChosen = true;
		if (!m_Session.RestoreEditScene(bytes))
		{
			m_ReplaceChosen = false;
			return false;
		}
		// A new history on the recovered world, which differs from the file until it is saved. Its copies stay until then.
		SyncHistory();
		m_History.MarkUnsaved();
		// With a newer copy beside it, the recovered world is copied again.
		if (newest)
			m_CopiedPoint = m_History.GetSavePoint();
		Log(LogLevel::Info, std::format("Recovered '{}' from its copy of {}: {} bytes, unsaved until you save ({})",
			SceneName(m_Session), Age(m_Offer->Time), bytes.size(), m_Commands.DescribeKeys("File.Save")));
		m_Offer.reset();
		return true;
	}

	void EditorSession::DiscardRecovery()
	{
		// A copy still writing goes with the others, and is not taken for one on disk afterwards.
		if (const auto result = m_Writer.Finish())
			FinishWrite(*result);
		if (!m_Offer)
		{
			Log(LogLevel::Info, "No recovery copy is offered");
			return;
		}
		m_Offer.reset();
		// This run's copies go with the offered one, so edits still unsaved are copied again.
		m_CopiedPoint.reset();
		const auto removed = m_Recovery.Remove(m_Session.GetSession().GetActiveDescription().Id);
		Log(LogLevel::Info, std::format("Discarded {} recovery cop{} of '{}'", removed, removed == 1 ? "y" : "ies",
			SceneName(m_Session)));
	}

	bool EditorSession::HasOutsideChange() const noexcept
	{
		return m_Session.GetSession().HasHeldReload();
	}

	void EditorSession::KeepMine()
	{
		if (!HasOutsideChange())
		{
			Log(LogLevel::Info, "The file has not changed on disk");
			return;
		}
		m_Session.GetSession().DropHeldReload();
		m_OutsideReported = false;
		Log(LogLevel::Info, std::format("Kept your edits; '{}' on disk differs from them until you save", SceneName(m_Session)));
	}

	void EditorSession::LoadFile()
	{
		if (!HasOutsideChange())
		{
			Log(LogLevel::Info, "The file has not changed on disk");
			return;
		}
		m_ReplaceChosen = true;
		m_Session.GetSession().ReleaseHeldReload();
		Log(LogLevel::Info, std::format("Loading '{}' from disk; the unsaved edits and their undo history are dropped",
			SceneName(m_Session)));
	}

	void EditorSession::Save()
	{
		// A drag held when Save is pressed ends as a step of its own, as for Play.
		SyncHistory();
		m_History.Commit();
		if (const auto result = m_Writer.Finish())
			FinishWrite(*result);
		auto& scenes = m_Session.GetSession();
		std::error_code ignored;
		if (!std::filesystem::exists(scenes.GetActivePath(), ignored) && m_MissingFile != scenes.GetActivePath())
		{
			m_MissingFile = scenes.GetActivePath();
			Log(LogLevel::Warning, std::format("Not saved: {} is gone, moved or deleted. Save again ({}) to write it",
				PathToUtf8(m_MissingFile), m_Commands.DescribeKeys("File.Save")));
			return;
		}
		m_MissingFile.clear();
		const auto start = std::chrono::steady_clock::now();
		auto file = CaptureScene(m_Session.GetEditScene());
		m_Writing = Writing{ true, m_History.GetSavePoint(), m_HistorySceneId, scenes.GetActiveDescription().Id,
			scenes.GetActivePath(), SceneName(m_Session), file.Entities.size(), MillisecondsSince(start) };
		// The scene session is told the bytes before they reach the file, so its watch never reloads them.
		m_Writer.Start(std::move(file), [&scenes, path = scenes.GetActivePath()](std::span<const std::byte> bytes)
		{
			scenes.ExpectWrite({ bytes.begin(), bytes.end() });
			Files::WriteAtomic(path, bytes);
		});
	}

	void EditorSession::WriteRecoveryCopy(SceneFile file)
	{
		if (!m_Recovery.IsEnabled())
			return;
		if (const auto result = m_Writer.Finish())
			FinishWrite(*result);
		const auto scene = m_Session.GetSession().GetActiveDescription().Id;
		m_Writing = Writing{ false, m_History.GetSavePoint(), m_HistorySceneId, scene, {}, SceneName(m_Session),
			file.Entities.size(), 0.0 };
		// The job owns a copy of the store (a path), so it never reaches into the editor.
		m_Writer.Start(std::move(file), [store = m_Recovery, scene, time = RecoveryStore::Clock::now(),
			keep = m_UserSettings.RecoveryCopies, offered = m_Offer ? m_Offer->Path : std::filesystem::path{}](
			std::span<const std::byte> bytes) mutable
		{
			store.Write(scene, bytes, time, keep, offered);
		});
	}

	void EditorSession::FinishWrite(const SceneWriter::Result& result)
	{
		if (!m_Writing)
			return;
		const auto writing = *std::exchange(m_Writing, std::nullopt);
		const bool current = writing.HistorySceneId == m_HistorySceneId;
		if (!result.Error.empty())
		{
			if (writing.Save)
				Log(LogLevel::Error, std::format("Cannot save '{}'; the edits stay unsaved: {}", writing.Name, result.Error));
			else
				Log(LogLevel::Warning, std::format("Cannot write a recovery copy of '{}': {}", writing.Name, result.Error));
			return;
		}
		if (!writing.Save)
		{
			if (current)
				m_CopiedPoint = writing.Point;
			Log(LogLevel::Info, std::format("Wrote a recovery copy of '{}' ({} bytes in {:.1f} ms)", writing.Name, result.Bytes,
				result.Milliseconds));
			return;
		}
		if (current && writing.Path != m_Session.GetSession().GetActivePath())
		{
			Log(LogLevel::Warning, std::format("The project moved the scene while it was saved to {}; the edits stay unsaved in '{}'",
				PathToUtf8(writing.Path), SceneName(m_Session)));
			return;
		}
		// Edits made while it wrote stay unsaved: the mark goes to the point the capture reflects.
		if (current)
			m_History.MarkSaved(writing.Point);
		if (m_Recovery.IsEnabled())
		{
			m_Recovery.Remove(writing.Scene);
			// Undoing back to a point copied before this save makes it unsaved again, with its copy gone.
			m_CopiedPoint.reset();
			if (m_RecoveryChecked == writing.Scene)
				m_Offer.reset();
		}
		Log(LogLevel::Info, std::format("Saved '{}': {} entities, {} bytes; the frame held {:.1f} ms for the capture, and the "
			"background encoded and wrote it in {:.1f} ms", writing.Name, writing.Entities, result.Bytes,
			writing.CaptureMilliseconds, result.Milliseconds));
	}

	void EditorSession::OnModuleActivated()
	{
		if (!m_Play)
			return;
		if (m_Check.Frames != 0)
			m_Check.Reloaded = true;
		std::vector<ECS::ComponentSchema> schemas;
		for (const auto* schema : m_Edit.GetRegistry().GetSchemas())
			schemas.push_back(*schema);
		auto& registry = m_Play->Registry;
		if (const auto error = registry.CheckMigration(schemas); !error.empty())
		{
			Log(LogLevel::Error, "The play world cannot take the reloaded game's components (" + error + "); play stops");
			m_StopRequested = true;
			return;
		}
		for (const auto& migration : registry.Migrate(schemas))
			Log(LogLevel::Info, std::format("Play world: migrated {} ({} values)", migration.Name, migration.Elements));
		for (const auto& schema : schemas)
			registry.RegisterSchema(schema);
	}

	void EditorSession::Report() const
	{
		if (m_Check.Frames == 0)
			return;
		if (!m_Check.Done)
			throw std::runtime_error("The Play and Stop check did not finish");
		if (!m_Check.Mismatch.empty())
			throw std::runtime_error("The Play and Stop check failed: " + m_Check.Mismatch);
		Log(LogLevel::Info, std::format("The Play and Stop check passed: after {} played frames, in which the game changed {} "
			"component section(s) of its copy, the edited world's capture is byte-identical ({} bytes)", m_Check.PlayedFrames,
			m_Check.ChangedByGame, m_Check.Before.size()));
	}
}
