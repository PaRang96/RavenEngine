// The player in the Battle scene (docs/CrowdsDesign.md, CR8): left-click a unit to select its company, which gets an outline,
// then left-click the ground to send the company there. An order reaches the fight as a record of the input stream (FD-47).

#include "SampleSystems.hpp"

#include "Raven/Components/OutlineComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Scene/SceneCommands.hpp"

#include <format>

namespace Samples
{
	void BattleCommandSystem(SystemContext& context)
	{
		const auto& world = context.World;
		auto* selection = world.Single<BattleSelectionComponent>();
		if (!selection)
			return;
		for (const auto& pick : context.Picks)
		{
			if (const auto* unit = world.TryGet<const BattleUnitComponent>(pick.Entity))
			{
				selection->Any = true;
				selection->Army = unit->Army;
				selection->Company = unit->Company;
				Log(LogLevel::Info, std::format("Selected company {} of the {} army; left-click the ground to send it there",
					unit->Company + 1, unit->Army == 0 ? "west" : "east"));
			}
			else if (selection->Any)
			{
				BattleOrderComponent order;
				order.Army = selection->Army;
				order.Company = selection->Company;
				order.Goal = pick.Point;
				context.Stream.Emit(order);
				Log(LogLevel::Info, std::format("Company {} goes to ({:.0f}, {:.0f})", order.Company + 1, order.Goal.X, order.Goal.Y));
			}
		}
	}

	// Outlines follow the selection: also for units that join the company later.
	void BattleSelectionSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* selection = world.Single<const BattleSelectionComponent>();
		// Before the first selection there is nothing to add or take away.
		if (!selection || !selection->Any)
			return;
		world.View<const ECS::ParentComponent, const ECS::StaticMeshComponent>().Each(
			[&](ECS::Entity entity, const ECS::ParentComponent& parent, const ECS::StaticMeshComponent&)
			{
				const auto* unit = world.TryGet<const BattleUnitComponent>(world.Resolve(parent.Parent));
				if (!unit)
					return;
				const bool selected = unit->Army == selection->Army && unit->Company == selection->Company &&
					unit->State != BattleState::Fallen;
				const bool outlined = world.TryGet<const ECS::OutlineComponent>(entity) != nullptr;
				if (selected && !outlined)
					context.Commands.Add(world.GetRef(entity), ECS::OutlineComponent{});
				else if (!selected && outlined)
					context.Commands.Remove<ECS::OutlineComponent>(world.GetRef(entity));
			});
	}
}
