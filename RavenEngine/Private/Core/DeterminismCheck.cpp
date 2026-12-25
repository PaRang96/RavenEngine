#include "Core/DeterminismCheck.hpp"

#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/Paths.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneCommands.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <algorithm>
#include <format>
#include <set>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		constexpr std::size_t MostSnapshotBytes = std::size_t{ 1 } << 30;
	}

	const InputState& DeterminismCheck::NextInput()
	{
		const auto frame = m_TicksThisRun;
		const auto held = [frame](Key key) -> bool
		{
			if (frame == 0)
				return false;
			switch (key)
			{
			case Key::W: return frame % 240 < 150;
			case Key::A: return frame % 180 >= 60 && frame % 180 < 100;
			case Key::D: return frame % 300 >= 200 && frame % 300 < 260;
			case Key::Space: return frame % 90 < 4;
			case Key::Q: return frame % 400 >= 320 && frame % 400 < 350;
			default: return false;
			}
		};
		m_Input.Events.clear();
		for (const Key key : { Key::W, Key::A, Key::D, Key::Space, Key::Q })
		{
			auto& state = m_Input.Keys[static_cast<std::size_t>(key)];
			const bool down = held(key);
			state.Pressed = down && !state.Down;
			state.Released = !down && state.Down;
			state.Down = down;
			if (state.Pressed || state.Released)
				m_Input.Events.push_back({ InputCode::FromKey(key),
					state.Pressed ? InputTransition::Pressed : InputTransition::Released });
		}
		return m_Input;
	}

	void DeterminismCheck::FramePhase(SceneCommands& commands)
	{
		if (m_Pass != Pass::Record || m_TicksThisRun != 30 || m_Spawned)
			return;
		m_Spawned = true;
		const auto debris = commands.Create("determinism-debris");
		commands.Add(debris, ECS::TransformComponent{});
	}

	void DeterminismCheck::AfterStep(const Scene& scene, const ECS::Registry& registry)
	{
		if (m_Pass == Pass::Done)
			return;
		++m_TicksThisRun;
		const auto bytes = WithoutPresentation(CaptureScene(scene), scene, registry).Encode();
		std::uint64_t hash = 14695981039346656037ull;
		for (const auto value : bytes)
			hash = (hash ^ static_cast<std::uint8_t>(value)) * 1099511628211ull;
		if (m_Pass == Pass::Record)
		{
			m_Hashes.push_back(hash);
			// Only the tick where the runs part needs its snapshot, and they usually part early.
			if (m_Snapshots.size() + 1 == m_Hashes.size() && m_SnapshotBytes + bytes.size() <= MostSnapshotBytes)
			{
				m_SnapshotBytes += bytes.size();
				m_Snapshots.push_back(bytes);
			}
			if (m_Hashes.size() == m_Ticks)
			{
				m_Pass = Pass::Compare;
				m_Restart = true;
				Log(LogLevel::Info, std::format("Determinism check: recorded {} ticks (tick 2 hash {:016x}, last {:016x}); "
					"restarting the scene", m_Ticks, m_Hashes[std::min<std::size_t>(2, m_Hashes.size() - 1)], hash));
			}
			return;
		}
		if (hash != m_Hashes[m_Compared] && !m_Diverged)
		{
			// Both snapshots, for `RavenSceneTool dump`, beside the executable.
			m_Diverged = m_Compared;
			const auto directory = Paths::GetExecutableDirectory();
			if (m_Compared < m_Snapshots.size())
				Files::WriteAtomic(directory / "DeterminismFirstRun.ravenscene", m_Snapshots[m_Compared]);
			else
				Log(LogLevel::Warning, std::format("The first run's scene after tick {} is not kept: run the check with fewer ticks "
					"before it to see where the difference starts", m_Compared));
			Files::WriteAtomic(directory / "DeterminismSecondRun.ravenscene", bytes);
		}
		if (++m_Compared == m_Ticks)
			m_Pass = Pass::Done;
	}

	void DeterminismCheck::Report() const
	{
		if (m_Pass != Pass::Done)
			throw std::runtime_error(std::format("Determinism check did not finish: the window closed after {} of {} ticks",
				m_Hashes.size() + m_Compared, std::size_t{ m_Ticks } * 2));
		if (m_Diverged)
			throw std::runtime_error(std::format("Determinism check failed: the runs first differ after tick {} of {}; "
				"the scenes are saved as DeterminismFirstRun/SecondRun.ravenscene beside the executable", *m_Diverged, m_Ticks));
		Log(LogLevel::Info, std::format("Determinism check passed: {} ticks matched, final hash {:016x}", m_Ticks,
			m_Hashes.back()));
	}

	SceneFile DeterminismCheck::WithoutPresentation(SceneFile file, const Scene& scene, const ECS::Registry& registry)
	{
		std::set<std::uint64_t> skipped;
		for (const auto& entity : file.Entities)
			if (const auto found = scene.Resolve(ECS::EntityRef{ entity.Id });
				!found.IsNull() && (registry.Has<ECS::PresentationComponent>(found) || registry.Has<ECS::ActiveCameraComponent>(found)))
				skipped.insert(entity.Id);
		if (skipped.empty())
			return file;
		std::erase_if(file.Entities, [&](const SceneFile::Entity& entity) { return skipped.contains(entity.Id); });
		for (auto& component : file.Components)
		{
			std::vector<std::size_t> kept;
			for (std::size_t row = 0; row < component.Entities.size(); ++row)
				if (!skipped.contains(component.Entities[row]))
					kept.push_back(row);
			if (kept.size() == component.Entities.size())
				continue;
			std::vector<std::byte> values;
			for (std::size_t field = 0; field < component.Fields.size(); ++field)
			{
				const auto size = component.Fields[field].Size;
				const auto* start = component.Values.data() + component.FieldOffset(field);
				for (const auto row : kept)
					values.insert(values.end(), start + row * size, start + (row + 1) * size);
			}
			std::vector<std::uint64_t> entities;
			for (const auto row : kept)
				entities.push_back(component.Entities[row]);
			component.Entities = std::move(entities);
			component.Values = std::move(values);
		}
		std::erase_if(file.Components, [](const SceneFile::Component& component) { return component.Entities.empty(); });
		return file;
	}
}
