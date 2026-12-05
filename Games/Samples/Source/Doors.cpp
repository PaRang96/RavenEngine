// Doors: the Puzzle's gate, which opens once its required rotators have turned into place and closes again when they
// turn back. Doors run with the puzzle, after the rotators, so a rotor that arrives this frame opens its door this frame;
// the goal check in Interaction sees the door's progress one frame later, which no one can see.

#include "SampleSystems.hpp"

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"

namespace Samples
{
	void DoorSystem(SystemContext& context)
	{
		if (!PuzzleRunning(context))
			return;
		const auto& scene = context.World;
		const float delta = Delta(context);
		// Read through const views and write only a door that moves, so doors at rest stamp no change ticks.
		scene.View<const DoorComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const DoorComponent& door, const ECS::TransformComponent&)
			{
				bool ready = door.RequiredCount > 0 && door.RequiredCount <= door.RequiredRotators.size();
				for (std::size_t i = 0; ready && i < door.RequiredCount; ++i)
				{
					const auto* rotor = scene.TryGet<const RotatorComponent>(scene.Resolve(door.RequiredRotators[i]));
					ready = rotor && rotor->Progress >= 1;
				}
				const float progress = Approach(door.Progress, ready, delta, door.Duration);
				if (progress == door.Progress)
					return;
				if (door.Progress < 1 && progress >= 1)
					Log(LogLevel::Info, "Gate opened");
				scene.TryGet<DoorComponent>(entity)->Progress = progress;
				scene.TryGet<ECS::TransformComponent>(entity)->Position = door.ClosedPosition + door.OpenOffset * progress;
			});
	}
}
