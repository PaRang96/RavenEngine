#include "Editor/EditorSession.hpp"

#include "Core/GameSession.hpp"
#include "Physics/PhysicsWorld.hpp"
#include "Raven/Core/GameInstance.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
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

	bool EditorSession::Prepare(DeveloperRequests& requests)
	{
		SyncHistory();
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
		// Holding the reload while there are unsaved edits is the saving step's (docs/EditorDesign.md, section 3.7).
		if (m_History.GetScene() && m_History.IsDirty())
			Log(LogLevel::Warning, "The edited scene was reloaded from its file; the unsaved edits and their undo history "
				"are gone");
		m_History.Reset(scene, m_Edit.GetRegistry());
		m_HistorySceneId = scene.GetSceneId();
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
		world->Description = m_Session.GetSession().GetActiveDescription();
		// The physics world mirrors the play world only; it binds to the new one at its first step. It lets go of a
		// previous play world (Shift+F8 while playing) before that world dies below.
		m_Physics.Clear();
		auto previous = std::exchange(m_Play, std::move(world));
		m_Session.SetPlayWorld(m_Play.get());
		previous.reset();
		m_PlayStarted = start;
		Log(LogLevel::Info, std::format("Playing a copy of '{}' ({} entities, copied in {:.1f} ms); Ctrl+F8 stops, Shift+F8 "
			"plays a fresh copy", SceneName(m_Session), file.Entities.size(), MillisecondsSince(start)));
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
