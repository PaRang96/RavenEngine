// Rotators: pivots that turn continuously (the benchmark grids, the beacons) or turn into place while their switch is
// on (the Puzzle's gate mechanism). They run with the puzzle: in free flight, in a scene with an attempt, while it is
// not paused (Space). After Interaction, so a switch picked this frame turns its rotor this frame.

#include "SampleSystems.hpp"

#include "Raven/Components/TransformComponent.hpp"

#include <cmath>
#include <numbers>

namespace Samples
{
	namespace
	{
		// The benchmark's live reload edit changes this value (scripts/Benchmark-Windows3D.py, hot_reload).
		constexpr float ContinuousRotationSpeed = 1.0f;

		// The angle in [-pi, pi]. std::remainder by a full turn returns an angle already in that range unchanged, so
		// skipping the call there gives the same bits for every finite and infinite input.
		float WrapAngle(float angle) noexcept
		{
			constexpr float halfTurn = std::numbers::pi_v<float>;
			return std::abs(angle) > halfTurn ? std::remainder(angle, 2.0f * halfTurn) : angle;
		}
	}

	bool PuzzleRunning(const SystemContext& context)
	{
		if (!FreeFlight(context))
			return false;
		const auto* attempt = context.World.Single<const AttemptComponent>();
		return attempt && !attempt->Paused;
	}

	void RotatorSystem(SystemContext& context)
	{
		if (!PuzzleRunning(context))
			return;
		const auto& scene = context.World;
		const float delta = Delta(context);
		// One mutable view marks every rotor changed. Only turning objects carry a rotor, so the only ones marked at rest
		// are switch-driven arms (two in the Puzzle). Writing only what moved took two lookups per moving rotor: 1.66 ms
		// at the 50k benchmark's 50,000 rotors against 0.43 ms this way (docs/VisualQualityDesign.md, V10 step 7).
		scene.View<RotatorComponent, ECS::TransformComponent>().Each(
			[&](ECS::Entity, RotatorComponent& rotor, ECS::TransformComponent& transform)
			{
				if (rotor.Switch.IsNull())
				{
					const auto offset = rotor.OffsetRotation + rotor.Rotation * (delta * ContinuousRotationSpeed);
					rotor.OffsetRotation = { WrapAngle(offset.X), WrapAngle(offset.Y), WrapAngle(offset.Z) };
					transform.Rotation = rotor.BaseRotation + rotor.OffsetRotation;
					return;
				}
				const auto* state = scene.TryGet<const SwitchComponent>(scene.Resolve(rotor.Switch));
				rotor.Progress = Approach(rotor.Progress, state && state->Active, delta, rotor.Duration);
				transform.Rotation = rotor.BaseRotation + rotor.Rotation * rotor.Progress;
			});
	}
}
