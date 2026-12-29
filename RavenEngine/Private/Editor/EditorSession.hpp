#pragma once

#include "Core/PlayWorld.hpp"
#include "Editor/AnimationPreview.hpp"
#include "Editor/EditHistory.hpp"
#include "Editor/EditorCommands.hpp"
#include "Editor/EditorSaving.hpp"
#include "Editor/EditorSettings.hpp"
#include "Editor/EditorViewport.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Raven
{
	class GameInstance;
	class GameSession;
	class JobSystem;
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
		// Edits still unsaved get a last recovery copy, whatever ends the run, and the next start offers it.
		~EditorSession();
		EditorSession(const EditorSession&) = delete;
		EditorSession& operator=(const EditorSession&) = delete;

		// What the destructor does for unsaved edits, for a process that may end without unwinding. A failure is logged.
		void KeepEditsOnExit() noexcept;

		// Before the game session's Prepare: F8 plays from editing, Shift+F8 plays a fresh copy, Ctrl+F8 stops. Clears
		// the requests it takes, so the game session sees only the rest (F8 still pauses and resumes while playing).
		// Restarting or changing the scene while editing would replace the edited world, so with unsaved edits it is
		// refused, with one log line. True when the active world switched.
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
		// The clips that play while editing.
		AnimationPreview& GetAnimationPreview() noexcept { return m_AnimationPreview; }
		void SetGameSettings(const EditorGameSettings& settings) noexcept { m_GameSettings = settings; }

		// Saving (section 3.7). The writer's workers, the recovery copies' folder (empty: none) and the user's limits;
		// copies older than the age limit are removed now, and the open scene's newest copy is offered.
		void SetSaving(JobSystem* workers, std::filesystem::path recoveryRoot, const EditorUserSettings& settings);
		// Captures the edited world now and writes its file in the background; the unsaved mark clears when the write
		// succeeds. A step held open (a drag) ends first. Waits for a write still in progress. When the file is gone, the
		// first save only says so: a moved file's new path arrives a moment later.
		void Save();
		// The two waiting choices, kept for the notices the next milestone draws (S7). Each returns false, logged, when
		// it has nothing to answer.
		bool HasRecoveryOffer() const noexcept { return m_Offer.has_value(); }
		// The newest recovery copy replaces the edited world, as unsaved edits; Discard removes the scene's copies.
		void RequestRecover() noexcept { m_RecoverRequested = true; }
		void DiscardRecovery();
		// The scene's file changed on disk while there were unsaved edits: keep the edits (a save overwrites the file),
		// or load the file and drop them.
		bool HasOutsideChange() const noexcept;
		void KeepMine();
		void LoadFile();

		bool IsCheckFinished() const noexcept { return m_Check.Frames != 0 && m_Check.Done; }
		// After the loop: throws unless the check found the edited world unchanged.
		void Report() const;

	private:
		// Play, Stop and Recover, as asked: true when the active world switched.
		bool SwitchWorld(DeveloperRequests& requests);
		void KeepUnsavedEdits();
		void Play();
		void Stop();
		void SyncHistory();
		void UpdateSaving();
		void CheckRecovery();
		bool Recover();
		// Starts a recovery copy of `file`, the edited world at the history's current point.
		void WriteRecoveryCopy(SceneFile file);
		void FinishWrite(const SceneWriter::Result& result);

		GameSession& m_Session;
		GameInstance& m_Edit;
		PhysicsWorld& m_Physics;
		std::unique_ptr<PlayWorld> m_Play;
		EditHistory m_History;
		EditorCommands m_Commands{ *this, m_Session };
		EditorGameSettings m_GameSettings;
		EditorViewport m_Viewport{ *this };
		AnimationPreview m_AnimationPreview;
		std::uint32_t m_HistorySceneId = 0;
		// Saving: one background write at a time, and what it is.
		SceneWriter m_Writer;
		struct Writing
		{
			bool Save = false;
			std::uint64_t Point = 0;
			std::uint32_t HistorySceneId = 0;
			AssetId Scene;
			// The file a save writes; the project may move the scene to another one meanwhile.
			std::filesystem::path Path;
			std::string Name;
			std::size_t Entities = 0;
			double CaptureMilliseconds = 0.0;
		};
		std::optional<Writing> m_Writing;
		RecoveryStore m_Recovery;
		EditorUserSettings m_UserSettings;
		// The scene whose copies were last looked at, the copy offered, and the point last copied.
		std::optional<AssetId> m_RecoveryChecked;
		std::optional<RecoveryStore::Copy> m_Offer;
		std::optional<std::uint64_t> m_CopiedPoint;
		std::chrono::steady_clock::time_point m_NextCopy{};
		bool m_RecoverRequested = false;
		bool m_OutsideReported = false;
		// The scene's file when a save found it missing: the next save writes it again.
		std::filesystem::path m_MissingFile;
		// The user chose to replace the edits (load the changed file, recover a copy): no warning that they are gone.
		bool m_ReplaceChosen = false;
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
