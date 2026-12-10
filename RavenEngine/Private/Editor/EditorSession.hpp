#pragma once

#include "Core/PlayWorld.hpp"
#include "Editor/EditHistory.hpp"
#include "Editor/EditorCommands.hpp"
#include "Editor/EditorSettings.hpp"
#include "Editor/EditorViewport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Raven
{
	class GameInstance;
	class GameSession;
	class PhysicsWorld;
	class RenderWorld;
	struct DeveloperRequests;

	// The editor's owner (docs/EditorDesign.md, section 3.1). The edited world is the scene session's, on the host's
	// registry; Play copies it into a play world with its own registry, scene, render and pick worlds, and Stop
	// destroys that world, so the edited one is never touched by the game. The game session drives whichever world is
	// active. Development runs only (T2).
	//
	// The Play and Stop check (`--edit-check [frames]`): Play after a few frames, let the game run the given number of
	// frames, Stop, and compare the edited world's capture with the one taken at Play; Report throws on a difference.
	class EditorSession
	{
	public:
		// `checkFrames` nonzero runs the Play and Stop check.
		EditorSession(GameSession& session, GameInstance& edit, PhysicsWorld& physics, std::uint32_t checkFrames = 0);
		~EditorSession();
		EditorSession(const EditorSession&) = delete;
		EditorSession& operator=(const EditorSession&) = delete;

		// Before the game session's Prepare: F8 plays from editing, Shift+F8 plays a fresh copy, Ctrl+F8 stops. Clears
		// the requests it takes, so the game session sees only the rest (F8 still pauses and resumes while playing).
		// True when the active world switched.
		bool Prepare(DeveloperRequests& requests);
		bool IsPlaying() const noexcept { return m_Play != nullptr; }
		// The render world of the active world: the play world's while playing, otherwise `edit`.
		RenderWorld& GetRenderWorld(RenderWorld& edit) noexcept;
		// After a game module activation: the play world takes the edit registry's schemas with the same field
		// migration the module applied there (docs/HotReloadDesign.md, H6). If it cannot, play stops at the next Prepare.
		void OnModuleActivated();

		// The history of the edited world (docs/EditorDesign.md, section 3.2), following the scene session's scene: when
		// the scene is replaced (its file changed outside the editor), the history starts again on the new one.
		EditHistory& GetHistory();
		// The command list (section 3.3) and the game's editor settings.
		EditorCommands& GetCommands() noexcept { return m_Commands; }
		const EditorGameSettings& GetGameSettings() const noexcept { return m_GameSettings; }
		// The scene view (section 3.5): the editor's camera, selection, hidden and locked entities, and grid.
		EditorViewport& GetViewport() noexcept { return m_Viewport; }
		void SetGameSettings(const EditorGameSettings& settings) noexcept { m_GameSettings = settings; }

		bool IsCheckFinished() const noexcept { return m_Check.Frames != 0 && m_Check.Done; }
		// After the loop: throws unless the check found the edited world unchanged.
		void Report() const;

	private:
		void Play();
		void Stop();
		void SyncHistory();

		GameSession& m_Session;
		GameInstance& m_Edit;
		PhysicsWorld& m_Physics;
		std::unique_ptr<PlayWorld> m_Play;
		EditHistory m_History;
		EditorCommands m_Commands{ *this, m_Session };
		EditorGameSettings m_GameSettings;
		EditorViewport m_Viewport{ *this };
		std::uint32_t m_HistorySceneId = 0;
		bool m_StopRequested = false;
		// Play to the first played frame: the frame after Play reports it (budget 3, docs/EditorDesign.md section 8).
		std::optional<std::chrono::steady_clock::time_point> m_PlayStarted;
		struct Check
		{
			std::uint32_t Frames = 0;
			std::uint64_t Frame = 0;
			std::uint64_t PlayedFrames = 0;
			std::vector<std::byte> Before;
			std::size_t ChangedByGame = 0;
			std::string Mismatch;
			// A game module activated during play migrated the edited world, so it is not compared.
			bool Reloaded = false;
			bool Done = false;
		} m_Check;
	};
}
