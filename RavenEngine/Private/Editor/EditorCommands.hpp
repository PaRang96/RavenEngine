#pragma once

#include "Input/InputRouter.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Raven
{
	class EditorSession;
	class GameSession;
	struct DeveloperRequests;

	// Where the editor is: editing the scene, or playing a copy of it.
	enum class EditorState : std::uint8_t
	{
		Editing = 1 << 0,
		Playing = 1 << 1,
	};

	// One editor command (docs/EditorDesign.md, section 3.3). Menus, right-click menus, the command search and the
	// Keys tab (M10) read the one list; keys reach a command through its action.
	struct EditorCommand
	{
		// Stable, for saved menus and searches: "Edit.Undo".
		std::string_view Name;
		// Shown through the string tables: UiText{ Label }.
		std::string_view Label;
		// The input action whose keys run it: the developer context's or the editor's.
		std::string_view Context;
		std::string_view Action;
		// The states it can run in, as EditorState bits. Two commands clash when they share a key in a shared state.
		std::uint8_t States = 0;
	};

	// Two commands, or an editor command and a developer action, that one key reaches in the same state; the earlier
	// context's wins, so the other never runs from that key.
	struct EditorKeyClash
	{
		std::string First;
		std::string Second;
		InputChord Chord;
	};

	// The editor's commands: their list, why each cannot run now, and running them.
	class EditorCommands
	{
	public:
		EditorCommands(EditorSession& editor, GameSession& session) noexcept : m_Editor(editor), m_Session(session) {}

		static std::span<const EditorCommand> GetList() noexcept;
		// The editor context's actions with their default keys, for InputRouter::AddEngineContext.
		static std::span<const EngineAction> GetEditorActions() noexcept;

		// Empty when the command can run now; otherwise why not, as a string-table key ("Only while editing").
		std::string_view GetUnavailableReason(const EditorCommand& command) const;
		// Runs a command by name, as a menu does. False, with the reason logged, when it cannot run now.
		bool Run(std::string_view name);

		// Before the editor's Prepare: runs the commands whose editor keys were pressed, and hands on the play commands
		// that Run took since the last frame. The developer keys' own requests are already in `requests`.
		void Update(const InputRouter& router, DeveloperRequests& requests);
		// Whether Run took the fixed-step command since the last call.
		bool TakeStep() noexcept { return std::exchange(m_Step, false); }

		// The command's first key as the router names it ("Ctrl+S"), or its label when it has none; for messages that
		// tell the user which key answers them. Known once Update has run.
		std::string DescribeKeys(std::string_view name) const;

		// Every clash under the router's current bindings, logged by the host when bindings change.
		static std::vector<EditorKeyClash> FindClashes(const InputRouter& router);

	private:
		bool Execute(const EditorCommand& command);

		EditorSession& m_Editor;
		GameSession& m_Session;
		const InputRouter* m_Router = nullptr;
		// Play commands from Run, joined to the next frame's requests.
		bool m_Play = false;
		bool m_PlayFresh = false;
		bool m_Pause = false;
		bool m_Stop = false;
		bool m_Step = false;
	};
}
