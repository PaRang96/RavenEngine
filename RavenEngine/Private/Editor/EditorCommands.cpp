#include "Editor/EditorCommands.hpp"

#include "Core/GameSession.hpp"
#include "Editor/EditorSession.hpp"
#include "Input/Shortcuts.hpp"
#include "Raven/Core/Log.hpp"

#include <algorithm>
#include <format>
#include <iterator>

namespace Raven
{
	namespace
	{
		constexpr std::string_view Undo = "Undo";
		constexpr std::string_view Redo = "Redo";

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
		};

		constexpr InputBinding UndoKeys[]{ { InputCode::FromKey(Key::Z), ShortcutModifier } };
		// Ctrl+Y and Ctrl+Shift+Z on Windows; Command+Shift+Z on a Mac.
		constexpr InputBinding RedoKeys[]{ { InputCode::FromKey(Key::Z), ShortcutModifier | Modifier::Shift },
			{ InputCode::FromKey(Key::Y), ShortcutModifier } };
		constexpr std::size_t RedoKeyCount = Platform::Capabilities.CommandKeyShortcuts ? 1 : 2;
		constexpr EngineAction EditorActions[]{
			{ Undo, UndoKeys },
			{ Redo, std::span(RedoKeys, RedoKeyCount) },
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
		return EditorActions;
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
			if (!(command.Action == Undo ? history.Undo() : history.Redo()))
				return false;
			Log(LogLevel::Info, std::format("{}: {} to undo, {} to redo", command.Label, history.GetUndoCount(),
				history.GetRedoCount()));
			return true;
		}
		// The play commands reach the editor and the game session through the next frame's requests.
		if (command.Name == "Play.Play")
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
		for (const auto& command : Commands)
			if (command.Context == EditorInput::Context && router.WasEnginePressed(command.Context, command.Action))
				Run(command.Name);
		requests.TogglePlay = requests.TogglePlay || std::exchange(m_Play, false) || std::exchange(m_Pause, false);
		requests.RestartPlay = requests.RestartPlay || std::exchange(m_PlayFresh, false);
		requests.StopPlay = requests.StopPlay || std::exchange(m_Stop, false);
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
		}
		return clashes;
	}
}
