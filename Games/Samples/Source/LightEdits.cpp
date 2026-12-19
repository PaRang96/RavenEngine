// Light edits for checking that global illumination follows them (docs/GlobalIlluminationDesign.md, G6 and G8): in
// free flight, L switches every local light off and on, J moves every local light 1 m along +Y (Shift+J moves them
// back), and K turns the sun 30 degrees about the vertical. Each stands for a designer's edit made while the game runs,
// and scripts/Benchmark3D.py's gi-edits mode times the light's response.

#include "SampleSystems.hpp"

#include "Raven/Components/LightingComponent.hpp"
#include "Raven/Components/LocalLightComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"

#include <cmath>
#include <numbers>

namespace Samples
{
	void LightEditSystem(SystemContext& context)
	{
		if (!FreeFlight(context))
			return;
		const auto& scene = context.World;
		const auto& input = context.Input;
		// A light switched off keeps its output negated, which lights nothing, so switching it on restores it.
		if (input.WasKeyPressed(Key::L))
		{
			bool on = false;
			scene.View<ECS::LocalLightComponent>().Each([&](ECS::Entity, ECS::LocalLightComponent& light)
			{
				light.Lumens = -light.Lumens;
				on = on || light.Lumens > 0.0f;
			});
			Log(LogLevel::Info, on ? "Local lights on" : "Local lights off");
		}
		if (input.WasKeyPressed(Key::J))
		{
			const bool back = input.IsKeyDown(Key::LeftShift) || input.IsKeyDown(Key::RightShift);
			scene.View<const ECS::LocalLightComponent, ECS::TransformComponent>().Each(
				[&](ECS::Entity, const ECS::LocalLightComponent&, ECS::TransformComponent& transform)
			{
				transform.Position.Y += back ? -1.0f : 1.0f;
			});
			Log(LogLevel::Info, back ? "Local lights moved back 1 m" : "Local lights moved 1 m");
		}
		if (input.WasKeyPressed(Key::K))
			if (auto* lighting = scene.Single<ECS::LightingComponent>())
			{
				constexpr float turn = std::numbers::pi_v<float> / 6.0f;
				const auto& direction = lighting->Direction;
				lighting->Direction = { direction.X * std::cos(turn) - direction.Y * std::sin(turn),
					direction.X * std::sin(turn) + direction.Y * std::cos(turn), direction.Z };
				Log(LogLevel::Info, "Sun turned 30 degrees");
			}
	}
}
