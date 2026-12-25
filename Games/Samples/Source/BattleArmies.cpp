// The Battle scene's armies (fixed step; docs/CrowdsDesign.md, CR7 and CR8): companies follow the player's orders, and for
// each fallen unit another walks in from behind its army, so the armies keep their size.

#include "SampleSystems.hpp"

#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/MaterialComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Scene/SceneCommands.hpp"

#include <numbers>
#include <vector>

namespace Samples
{
	Vec3 PlaceInCompany(const BattleComponent& battle, const BattleUnitComponent& unit)
	{
		// Ten wide and ten deep, as the scene's generator sets the companies up.
		constexpr std::uint16_t Wide = 10;
		constexpr float Middle = 0.5f * static_cast<float>(Wide - 1);
		const float rank = static_cast<float>(unit.Place / Wide) - Middle, file = static_cast<float>(unit.Place % Wide) - Middle;
		return { rank * battle.Spacing, file * battle.Spacing, 0.0f };
	}

	void BattleOrderSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* battle = world.Single<const BattleComponent>();
		if (!battle)
			return;
		context.Stream.ForEach<BattleOrderComponent>([&](const BattleOrderComponent& order, std::uint8_t)
		{
			world.View<BattleUnitComponent, ECS::MoverGoalComponent>().Each(
				[&](ECS::Entity, BattleUnitComponent& unit, ECS::MoverGoalComponent& goal)
				{
					if (unit.Army != order.Army || unit.Company != order.Company)
						return;
					goal.Goal = order.Goal;
					goal.Offset = PlaceInCompany(*battle, unit);
					goal.Arrived = false;
					// Out of its place among the others.
					goal.KeepsApart = false;
				});
		});
	}

	void BattleReinforcementSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* battle = world.Single<const BattleComponent>();
		if (!battle)
			return;
		struct Replacement
		{
			ECS::Entity Old;
			ECS::EntityRef New;
		};
		static std::vector<Replacement> replacements;
		replacements.clear();
		world.View<const BattleUnitComponent>().Each([&](ECS::Entity entity, const BattleUnitComponent& unit)
		{
			if (unit.State != BattleState::Fallen)
				return;
			// Another sets out in the step it fell, so the armies keep their strength; the body lies a while longer.
			if (unit.Timer == 0.0f)
				replacements.push_back({ entity, {} });
			else if (unit.Timer >= battle->FallenSeconds)
				context.Commands.Destroy(world.GetRef(entity));
		});
		if (replacements.empty())
			return;
		// New units get their persistent IDs in this order, and a view's is not the same on every run.
		std::ranges::sort(replacements, {}, [&](const Replacement& item) { return world.GetRef(item.Old).Id; });
		auto& commands = context.Commands;
		for (auto& [old, created] : replacements)
		{
			auto unit = *world.TryGet<const BattleUnitComponent>(old);
			const auto* fallen = world.TryGet<const ECS::TransformComponent>(old);
			const auto* played = world.TryGet<const ECS::AnimatorComponent>(old);
			const auto* sent = world.TryGet<const ECS::MoverGoalComponent>(old);
			if (!fallen || !played || !sent)
				continue;
			const float side = unit.Army == 0 ? -1.0f : 1.0f;
			auto transform = *fallen;
			// Somewhere behind the army, a few metres deep so that those who arrive together do not start in one place.
			transform.Position = { side * (battle->RearDistance + 6.0f * NextRandom(unit.Random)),
				(NextRandom(unit.Random) - 0.5f) * battle->RearWidth, 0.0f };
			transform.Rotation = { 0.0f, 0.0f, -side * 0.5f * std::numbers::pi_v<float> };
			ECS::MoverGoalComponent goal;
			// Where its company was last sent.
			goal.Goal = sent->Goal;
			goal.Offset = sent->Offset;
			goal.KeepsApart = true;
			ECS::AnimatorComponent animator;
			animator.Skeleton = played->Skeleton;
			animator.Clip = battle->Walks[0];
			unit.State = BattleState::Ready;
			unit.Health = battle->Health;
			unit.Timer = 0.0f;
			unit.Target = {};
			created = commands.Create();
			commands.Add(created, transform);
			commands.Add(created, BattleMover(*battle, unit.Army));
			commands.Add(created, goal);
			commands.Add(created, animator);
			commands.Add(created, unit);
		}
		struct Part
		{
			std::uint64_t Id = 0;
			ECS::EntityRef Parent;
			ECS::StaticMeshComponent Mesh;
			ECS::MaterialComponent Material;
			ECS::TransformComponent Transform;
		};
		static std::vector<Part> parts;
		parts.clear();
		// The meshes are children; one pass finds those of all the fallen.
		world.View<const ECS::ParentComponent, const ECS::StaticMeshComponent, const ECS::MaterialComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::ParentComponent& parent, const ECS::StaticMeshComponent& mesh, const ECS::MaterialComponent& material,
				const ECS::TransformComponent& transform)
			{
				const auto of = std::ranges::find_if(replacements, [&](const Replacement& item) { return world.GetRef(item.Old) == parent.Parent; });
				if (of != replacements.end() && !of->New.IsNull())
					parts.push_back({ world.GetRef(entity).Id, of->New, mesh, material, transform });
			});
		std::ranges::sort(parts, {}, &Part::Id);
		for (const auto& part : parts)
		{
			const auto child = commands.Create();
			commands.Add(child, part.Transform);
			commands.Add(child, part.Mesh);
			commands.Add(child, part.Material);
			commands.SetParent(child, part.Parent);
		}
	}
}
