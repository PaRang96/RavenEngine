#include "Editor/EditorCommands.hpp"

#include "Core/GameSession.hpp"
#include "Editor/EditorSession.hpp"
#include "Editor/EditorViewport.hpp"
#include "Input/Shortcuts.hpp"
#include "Raven/Core/Log.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <iterator>

namespace Raven
{
	namespace
	{
		constexpr std::string_view Undo = "Undo";
		constexpr std::string_view Redo = "Redo";
		// The scene view's (F6, docs/EditorDesign.md, section 3.5).
		constexpr std::string_view Frame = "Frame";
		constexpr std::string_view SelectNone = "SelectNone";
		constexpr std::string_view Hide = "Hide";
		constexpr std::string_view UnhideAll = "UnhideAll";
		constexpr std::string_view Lock = "Lock";
		constexpr std::string_view UnlockAll = "UnlockAll";
		constexpr std::string_view ViewPerspective = "ViewPerspective";
		constexpr std::string_view ViewTop = "ViewTop";
		constexpr std::string_view ViewFront = "ViewFront";
		constexpr std::string_view ViewSide = "ViewSide";
		constexpr std::string_view ToggleGrid = "ToggleGrid";
		// The tools (F7).
		constexpr std::string_view ToolSelect = "ToolSelect";
		constexpr std::string_view ToolMove = "ToolMove";
		constexpr std::string_view ToolRotate = "ToolRotate";
		constexpr std::string_view ToolScale = "ToolScale";
		constexpr std::string_view ToolAxes = "ToolAxes";
		// The clip preview (docs/CharactersDesign.md, CH5).
		constexpr std::string_view PlayAnimation = "PlayAnimation";
		constexpr std::string_view NextClip = "NextClip";
		constexpr std::string_view PreviousClip = "PreviousClip";
		// Saving (F8): the recovery offer's and the outside change's two choices each, for the notices of S7.
		constexpr std::string_view Save = "Save";
		constexpr std::string_view Recover = "Recover";
		constexpr std::string_view DiscardRecovery = "DiscardRecovery";
		constexpr std::string_view KeepMine = "KeepMine";
		constexpr std::string_view LoadFile = "LoadFile";

		constexpr std::uint8_t Editing = static_cast<std::uint8_t>(EditorState::Editing);
		constexpr std::uint8_t Playing = static_cast<std::uint8_t>(EditorState::Playing);

		// The commands F1 and F2 made possible (docs/EditorDesign.md, F5). The play commands keep the developer keys
		// (section 3.3): F8 plays while editing and pauses while playing, so its two commands never share a state.
		constexpr EditorCommand Commands[]{
			{ "Play.Play", "Play", DeveloperInput::Context, DeveloperInput::TogglePlay, Editing },
			{ "Play.PlayFresh", "Play a fresh copy", DeveloperInput::Context, DeveloperInput::RestartPlay, Editing | Playing },
			{ "Play.Pause", "Pause or resume", DeveloperInput::Context, DeveloperInput::TogglePlay, Playing },
			{ "Play.Step", "Advance one fixed step", DeveloperInput::Context, DeveloperInput::StepFixed, Playing },
			{ "Play.Stop", "Stop", DeveloperInput::Context, DeveloperInput::StopPlay, Playing },
			{ "Edit.Undo", "Undo", EditorInput::Context, Undo, Editing },
			{ "Edit.Redo", "Redo", EditorInput::Context, Redo, Editing },
			{ "View.Frame", "Frame the selection", EditorInput::Context, Frame, Editing },
			{ "Selection.Clear", "Select nothing", EditorInput::Context, SelectNone, Editing },
			{ "Selection.Hide", "Hide the selection", EditorInput::Context, Hide, Editing },
			{ "Selection.UnhideAll", "Show everything hidden", EditorInput::Context, UnhideAll, Editing },
			{ "Selection.Lock", "Lock the selection", EditorInput::Context, Lock, Editing },
			{ "Selection.UnlockAll", "Unlock everything", EditorInput::Context, UnlockAll, Editing },
			{ "View.Perspective", "Perspective view", EditorInput::Context, ViewPerspective, Editing },
			{ "View.Top", "Top view", EditorInput::Context, ViewTop, Editing },
			{ "View.Front", "Front view", EditorInput::Context, ViewFront, Editing },
			{ "View.Side", "Side view", EditorInput::Context, ViewSide, Editing },
			{ "View.Grid", "Show or hide the grid", EditorInput::Context, ToggleGrid, Editing },
			{ "Tool.Select", "Select tool", EditorInput::Context, ToolSelect, Editing },
			{ "Tool.Move", "Move tool", EditorInput::Context, ToolMove, Editing },
			{ "Tool.Rotate", "Rotate tool", EditorInput::Context, ToolRotate, Editing },
			{ "Tool.Scale", "Scale tool", EditorInput::Context, ToolScale, Editing },
			{ "Tool.Axes", "Switch between world and local axes", EditorInput::Context, ToolAxes, Editing },
			{ "Animation.Play", "Play or stop the characters' clips", EditorInput::Context, PlayAnimation, Editing },
			{ "Animation.NextClip", "Play the next clip", EditorInput::Context, NextClip, Editing },
			{ "Animation.PreviousClip", "Play the previous clip", EditorInput::Context, PreviousClip, Editing },
			{ "File.Save", "Save the scene", EditorInput::Context, Save, Editing },
			{ "File.Recover", "Recover the unsaved edits", EditorInput::Context, Recover, Editing },
			{ "File.DiscardRecovery", "Discard the recovery copy", EditorInput::Context, DiscardRecovery, Editing },
			{ "File.KeepMine", "Keep my edits over the changed file", EditorInput::Context, KeepMine, Editing },
			{ "File.LoadFile", "Load the changed file, dropping my edits", EditorInput::Context, LoadFile, Editing },
		};

		constexpr InputBinding UndoKeys[]{ { InputCode::FromKey(Key::Z), ShortcutModifier } };
		// Ctrl+Y and Ctrl+Shift+Z on Windows; Command+Shift+Z on a Mac.
		constexpr InputBinding RedoKeys[]{ { InputCode::FromKey(Key::Z), ShortcutModifier | Modifier::Shift },
			{ InputCode::FromKey(Key::Y), ShortcutModifier } };
		constexpr std::size_t RedoKeyCount = Platform::Capabilities.CommandKeyShortcuts ? 1 : 2;
		constexpr InputBinding FrameKeys[]{ { InputCode::FromKey(Key::F) } };
		constexpr InputBinding SelectNoneKeys[]{ { InputCode::FromKey(Key::Escape) } };
		constexpr InputBinding HideKeys[]{ { InputCode::FromKey(Key::H) } };
		constexpr InputBinding UnhideAllKeys[]{ { InputCode::FromKey(Key::H), Modifier::Alt } };
		constexpr InputBinding LockKeys[]{ { InputCode::FromKey(Key::L) } };
		constexpr InputBinding UnlockAllKeys[]{ { InputCode::FromKey(Key::L), Modifier::Alt } };
		constexpr InputBinding PerspectiveKeys[]{ { InputCode::FromKey(Key::Digit1), Modifier::Alt } };
		constexpr InputBinding TopKeys[]{ { InputCode::FromKey(Key::Digit2), Modifier::Alt } };
		constexpr InputBinding FrontKeys[]{ { InputCode::FromKey(Key::Digit3), Modifier::Alt } };
		constexpr InputBinding SideKeys[]{ { InputCode::FromKey(Key::Digit4), Modifier::Alt } };
		constexpr InputBinding GridKeys[]{ { InputCode::FromKey(Key::G) } };
		constexpr InputBinding ToolSelectKeys[]{ { InputCode::FromKey(Key::Q) } };
		constexpr InputBinding ToolMoveKeys[]{ { InputCode::FromKey(Key::W) } };
		constexpr InputBinding ToolRotateKeys[]{ { InputCode::FromKey(Key::E) } };
		constexpr InputBinding ToolScaleKeys[]{ { InputCode::FromKey(Key::R) } };
		constexpr InputBinding ToolAxesKeys[]{ { InputCode::FromKey(Key::X) } };
		constexpr InputBinding PlayAnimationKeys[]{ { InputCode::FromKey(Key::Space) } };
		constexpr InputBinding NextClipKeys[]{ { InputCode::FromKey(Key::Period) } };
		constexpr InputBinding PreviousClipKeys[]{ { InputCode::FromKey(Key::Comma) } };
		constexpr InputBinding SaveKeys[]{ { InputCode::FromKey(Key::S), ShortcutModifier } };
		constexpr InputBinding RecoverKeys[]{ { InputCode::FromKey(Key::R), ShortcutModifier | Modifier::Shift } };
		constexpr InputBinding DiscardRecoveryKeys[]{ { InputCode::FromKey(Key::D), ShortcutModifier | Modifier::Shift } };
		constexpr InputBinding KeepMineKeys[]{ { InputCode::FromKey(Key::K), ShortcutModifier | Modifier::Shift } };
		constexpr InputBinding LoadFileKeys[]{ { InputCode::FromKey(Key::L), ShortcutModifier | Modifier::Shift } };
		constexpr EngineAction CommandActions[]{
			{ Undo, UndoKeys },
			{ Redo, std::span(RedoKeys, RedoKeyCount) },
			{ Frame, FrameKeys },
			{ SelectNone, SelectNoneKeys },
			{ Hide, HideKeys },
			{ UnhideAll, UnhideAllKeys },
			{ Lock, LockKeys },
			{ UnlockAll, UnlockAllKeys },
			{ ViewPerspective, PerspectiveKeys },
			{ ViewTop, TopKeys },
			{ ViewFront, FrontKeys },
			{ ViewSide, SideKeys },
			{ ToggleGrid, GridKeys },
			{ ToolSelect, ToolSelectKeys },
			{ ToolMove, ToolMoveKeys },
			{ ToolRotate, ToolRotateKeys },
			{ ToolScale, ToolScaleKeys },
			{ ToolAxes, ToolAxesKeys },
			{ PlayAnimation, PlayAnimationKeys },
			{ NextClip, NextClipKeys },
			{ PreviousClip, PreviousClipKeys },
			{ Save, SaveKeys },
			{ Recover, RecoverKeys },
			{ DiscardRecovery, DiscardRecoveryKeys },
			{ KeepMine, KeepMineKeys },
			{ LoadFile, LoadFileKeys },
		};

		const EditorCommand* Find(std::string_view name) noexcept
		{
			const auto found = std::find_if(std::begin(Commands), std::end(Commands),
				[&](const EditorCommand& command) { return command.Name == name; });
			return found == std::end(Commands) ? nullptr : &*found;
		}

		bool SameChord(const InputBinding& left, const InputBinding& right) noexcept
		{
			return left.Code == right.Code && left.Modifiers == right.Modifiers;
		}
	}

	std::span<const EditorCommand> EditorCommands::GetList() noexcept
	{
		return Commands;
	}

	std::span<const EngineAction> EditorCommands::GetEditorActions() noexcept
	{
		// The commands' actions, then the scene view's navigation and selection.
		static const std::vector<EngineAction> actions = []
		{
			std::vector<EngineAction> all(std::begin(CommandActions), std::end(CommandActions));
			const auto view = EditorViewport::GetActions();
			all.insert(all.end(), view.begin(), view.end());
			return all;
		}();
		return actions;
	}

	std::string_view EditorCommands::GetUnavailableReason(const EditorCommand& command) const
	{
		const std::uint8_t state = m_Editor.IsPlaying() ? Playing : Editing;
		if ((command.States & state) == 0)
			return state == Playing ? "Only while editing" : "Only while playing";
		if (command.Action == DeveloperInput::StepFixed && m_Session.IsPlaying())
			return "Only while paused";
		if (command.Action == Undo && m_Editor.GetHistory().GetUndoCount() == 0)
			return "Nothing to undo";
		if (command.Action == Redo && m_Editor.GetHistory().GetRedoCount() == 0)
			return "Nothing to redo";
		if ((command.Action == Frame || command.Action == Hide || command.Action == Lock) &&
			m_Editor.GetViewport().GetSelection().empty())
			return "Nothing is selected";
		if ((command.Action == Recover || command.Action == DiscardRecovery) && !m_Editor.HasRecoveryOffer())
			return "No recovery copy is offered";
		if ((command.Action == KeepMine || command.Action == LoadFile) && !m_Editor.HasOutsideChange())
			return "The file has not changed on disk";
		return {};
	}

	bool EditorCommands::Run(std::string_view name)
	{
		const auto* command = Find(name);
		if (!command)
		{
			Log(LogLevel::Warning, "Unknown editor command: " + std::string(name));
			return false;
		}
		if (const auto reason = GetUnavailableReason(*command); !reason.empty())
		{
			Log(LogLevel::Info, std::string(command->Label) + ": " + std::string(reason));
			return false;
		}
		return Execute(*command);
	}

	bool EditorCommands::Execute(const EditorCommand& command)
	{
		if (command.Action == Undo || command.Action == Redo)
		{
			auto& history = m_Editor.GetHistory();
			// Its time is budget 4 (docs/EditorDesign.md, section 8): within one frame.
			const auto start = std::chrono::steady_clock::now();
			if (!(command.Action == Undo ? history.Undo() : history.Redo()))
				return false;
			const std::chrono::duration<double, std::milli> time = std::chrono::steady_clock::now() - start;
			Log(LogLevel::Info, std::format("{}: {} to undo, {} to redo ({:.2f} ms)", command.Label, history.GetUndoCount(),
				history.GetRedoCount(), time.count()));
			return true;
		}
		if (command.Action == Save)
		{
			m_Editor.Save();
			return true;
		}
		if (command.Action == Recover)
			m_Editor.RequestRecover();
		else if (command.Action == DiscardRecovery)
			m_Editor.DiscardRecovery();
		else if (command.Action == KeepMine)
			m_Editor.KeepMine();
		else if (command.Action == LoadFile)
			m_Editor.LoadFile();
		if (command.Action == Recover || command.Action == DiscardRecovery || command.Action == KeepMine ||
			command.Action == LoadFile)
			return true;
		auto& preview = m_Editor.GetAnimationPreview();
		if (command.Action == PlayAnimation)
			preview.Toggle();
		else if (command.Action == NextClip || command.Action == PreviousClip)
			preview.ChangeClip(command.Action == NextClip ? 1 : -1);
		auto& viewport = m_Editor.GetViewport();
		if (command.Action == Frame)
			viewport.FrameSelection(m_Session);
		else if (command.Action == SelectNone)
			viewport.ClearSelection();
		else if (command.Action == Hide)
			viewport.HideSelection();
		else if (command.Action == UnhideAll)
			viewport.UnhideAll();
		else if (command.Action == Lock)
			viewport.LockSelection();
		else if (command.Action == UnlockAll)
			viewport.UnlockAll();
		else if (command.Action == ViewPerspective)
			viewport.SetViewMode(EditorViewMode::Perspective);
		else if (command.Action == ViewTop)
			viewport.SetViewMode(EditorViewMode::Top);
		else if (command.Action == ViewFront)
			viewport.SetViewMode(EditorViewMode::Front);
		else if (command.Action == ViewSide)
			viewport.SetViewMode(EditorViewMode::Side);
		else if (command.Action == ToggleGrid)
			viewport.ToggleGrid();
		else if (command.Action == ToolSelect)
			viewport.SetTool(EditorTool::Select);
		else if (command.Action == ToolMove)
			viewport.SetTool(EditorTool::Move);
		else if (command.Action == ToolRotate)
			viewport.SetTool(EditorTool::Rotate);
		else if (command.Action == ToolScale)
			viewport.SetTool(EditorTool::Scale);
		else if (command.Action == ToolAxes)
			viewport.ToggleHandleSpace();
		// The play commands reach the editor and the game session through the next frame's requests.
		else if (command.Name == "Play.Play")
			m_Play = true;
		else if (command.Name == "Play.PlayFresh")
			m_PlayFresh = true;
		else if (command.Name == "Play.Pause")
			m_Pause = true;
		else if (command.Name == "Play.Stop")
			m_Stop = true;
		else if (command.Name == "Play.Step")
			m_Step = true;
		return true;
	}

	void EditorCommands::Update(const InputRouter& router, DeveloperRequests& requests)
	{
		m_Router = &router;
		// While the look button is held the keys fly the camera, so the editor's keys run no command.
		const bool flying = router.IsEngineDown(EditorInput::Context, EditorViewInput::Look);
		for (const auto& command : Commands)
			if (command.Context == EditorInput::Context && !flying &&
				router.WasEnginePressed(command.Context, command.Action))
				Run(command.Name);
		requests.TogglePlay = requests.TogglePlay || std::exchange(m_Play, false) || std::exchange(m_Pause, false);
		requests.RestartPlay = requests.RestartPlay || std::exchange(m_PlayFresh, false);
		requests.StopPlay = requests.StopPlay || std::exchange(m_Stop, false);
	}

	std::string EditorCommands::DescribeKeys(std::string_view name) const
	{
		const auto* command = Find(name);
		if (!command)
			return std::string(name);
		if (m_Router)
			if (const auto keys = m_Router->GetBindings(command->Context, command->Action); !keys.empty())
				return m_Router->GetDisplayName({ keys.front().Code, keys.front().Modifiers });
		return std::string(command->Label);
	}

	std::vector<EditorKeyClash> EditorCommands::FindClashes(const InputRouter& router)
	{
		std::vector<EditorKeyClash> clashes;
		const auto add = [&](std::string_view first, std::string_view second, std::span<const InputBinding> left,
			std::span<const InputBinding> right)
		{
			for (const auto& key : left)
				if (std::any_of(right.begin(), right.end(), [&](const InputBinding& other) { return SameChord(key, other); }))
					clashes.push_back({ std::string(first), std::string(second), { key.Code, key.Modifiers } });
		};
		// Commands that share a state and a key, unless they are one action's (F8: Play and Pause).
		for (auto first = std::begin(Commands); first != std::end(Commands); ++first)
			for (auto second = std::next(first); second != std::end(Commands); ++second)
				if ((first->States & second->States) != 0 &&
					(first->Context != second->Context || first->Action != second->Action))
					add(first->Name, second->Name, router.GetBindings(first->Context, first->Action),
						router.GetBindings(second->Context, second->Action));
		// A developer action that is no command works in every state, before the editor's keys.
		for (const auto& developer : router.GetActionNames(DeveloperInput::Context))
		{
			if (std::any_of(std::begin(Commands), std::end(Commands), [&](const EditorCommand& command)
				{ return command.Context == DeveloperInput::Context && command.Action == developer; }))
				continue;
			for (const auto& command : Commands)
				if (command.Context == EditorInput::Context)
					add(developer, command.Name, router.GetBindings(DeveloperInput::Context, developer),
						router.GetBindings(command.Context, command.Action));
			for (const auto& action : EditorViewport::GetActions())
				add(developer, action.Name, router.GetBindings(DeveloperInput::Context, developer),
					router.GetBindings(EditorInput::Context, action.Name));
		}
		// The scene view's navigation and selection work only while editing, beside the editing commands and each other.
		const auto view = EditorViewport::GetActions();
		for (auto first = view.begin(); first != view.end(); ++first)
		{
			for (const auto& command : Commands)
				if (command.Context == EditorInput::Context && (command.States & Editing) != 0 &&
					!EditorViewInput::IsFly(first->Name))
					add(first->Name, command.Name, router.GetBindings(EditorInput::Context, first->Name),
						router.GetBindings(command.Context, command.Action));
			for (auto second = std::next(first); second != view.end(); ++second)
				add(first->Name, second->Name, router.GetBindings(EditorInput::Context, first->Name),
					router.GetBindings(EditorInput::Context, second->Name));
		}
		return clashes;
	}
}
