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
		// Read through const views and write only a rotor that moves, so rotors at rest stamp no change ticks.
		scene.View<const RotatorComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const RotatorComponent& rotor, const ECS::TransformComponent&)
			{
				if (rotor.Switch.IsNull())
				{
					const auto offset = rotor.OffsetRotation + rotor.Rotation * (delta * ContinuousRotationSpeed);
					const Vec3 wrapped{ WrapAngle(offset.X), WrapAngle(offset.Y), WrapAngle(offset.Z) };
					if (wrapped.X == rotor.OffsetRotation.X && wrapped.Y == rotor.OffsetRotation.Y &&
						wrapped.Z == rotor.OffsetRotation.Z)
						return;
					scene.TryGet<RotatorComponent>(entity)->OffsetRotation = wrapped;
					scene.TryGet<ECS::TransformComponent>(entity)->Rotation = rotor.BaseRotation + wrapped;
					return;
				}
				const auto* state = scene.TryGet<const SwitchComponent>(scene.Resolve(rotor.Switch));
				const float progress = Approach(rotor.Progress, state && state->Active, delta, rotor.Duration);
				if (progress == rotor.Progress)
					return;
				scene.TryGet<RotatorComponent>(entity)->Progress = progress;
				scene.TryGet<ECS::TransformComponent>(entity)->Rotation = rotor.BaseRotation + rotor.Rotation * progress;
			});
	}
}
