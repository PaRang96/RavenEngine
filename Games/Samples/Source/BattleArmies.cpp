// The Battle scene's armies (fixed step; docs/CrowdsDesign.md, CR7, CR8 and section 19): companies take the shape and place
// the player orders, and for each fallen unit another walks in from behind its army, so the armies keep their size.

#include "SampleSystems.hpp"

#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Components/MaterialComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Math/PlaceMatching.hpp"
#include "Raven/Scene/SceneCommands.hpp"

#include <algorithm>
#include <format>
#include <numbers>
#include <optional>
#include <vector>

namespace Samples
{
	void BattleOrderSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* battle = world.Single<const BattleComponent>();
		if (!battle)
			return;
		struct Member
		{
			std::uint64_t Id = 0;
			ECS::Entity Entity;
			Vec3 Position{};
		};
		static std::vector<Member> members;
		static std::vector<Vec3> from, places;
		static std::vector<std::uint32_t> placeOf;
		static std::vector<std::vector<std::uint16_t>> filePlaces;
		context.Stream.ForEach<BattleOrderComponent>([&](const BattleOrderComponent& order, std::uint8_t)
		{
			members.clear();
			world.View<BattleUnitComponent, ECS::MoverGoalComponent, const ECS::TransformComponent>().Each(
				[&](ECS::Entity entity, BattleUnitComponent& unit, ECS::MoverGoalComponent& goal, const ECS::TransformComponent& transform)
				{
					if (unit.Army != order.Army || unit.Company != order.Company)
						return;
					unit.Wide = std::max<std::uint16_t>(order.Wide, 1);
					unit.FacingX = order.FacingX;
					unit.FacingY = order.FacingY;
					unit.Stance = order.Stance;
					// The fallen pass the order on to the units that replace them.
					goal.Goal = order.Goal;
					if (unit.State != BattleState::Fallen)
						members.push_back({ world.GetRef(entity).Id, entity, transform.Position });
				});
			// The new places, one for each unit, matched so that the units keep their order across and front to back; then
			// a rock in the ranks leaves a hole and the men behind it stand behind it, as the formation's upkeep keeps them.
			std::ranges::sort(members, {}, &Member::Id);
			from.clear();
			places.clear();
			BattleUnitComponent shape;
			shape.Wide = std::max<std::uint16_t>(order.Wide, 1);
			shape.FacingX = order.FacingX;
			shape.FacingY = order.FacingY;
			for (std::size_t index = 0; index < members.size(); ++index)
			{
				from.push_back(members[index].Position);
				shape.Place = static_cast<std::uint16_t>(index);
				places.push_back(order.Goal + PlaceInCompany(*battle, shape));
			}
			placeOf.resize(members.size());
			MatchPlaces(from, places, { order.FacingX, order.FacingY, 0.0f }, shape.Wide, placeOf);
			// Each file's men in the matched shape take its open places front to back (FillFile).
			const auto ground = FindOpenGround(context.Physics, *battle, shape, order.Goal);
			const std::size_t count = members.size(), wide = shape.Wide;
			filePlaces.resize(std::max(filePlaces.size(), wide));
			std::size_t empty = 0;
			for (std::size_t file = 0; file < wide; ++file)
				empty += FillFile(ground, shape.Wide, file, count / wide + (file < count % wide ? 1 : 0), filePlaces[file]);
			for (std::size_t index = 0; index < members.size(); ++index)
			{
				auto& unit = *world.TryGet<BattleUnitComponent>(members[index].Entity);
				auto& goal = *world.TryGet<ECS::MoverGoalComponent>(members[index].Entity);
				unit.Place = filePlaces[placeOf[index] % wide][placeOf[index] / wide];
				unit.Marching = true;
				goal.Offset = PlaceInCompany(*battle, unit);
				goal.Arrived = false;
				// Out of its place among the others.
				goal.KeepsApart = false;
			}
			if (empty > 0)
				Log(LogLevel::Info, std::format("Company {} of the {} army stands round {} {} where the ground cannot be walked on",
					order.Company + 1, order.Army == 0 ? "west" : "east", empty, empty == 1 ? "place" : "places"));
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
			// The fallen unit's, which its meshes name as their parent.
			ECS::EntityRef OldRef;
		};
		static std::vector<Replacement> replacements;
		replacements.clear();
		world.View<const BattleUnitComponent>().Each([&](ECS::Entity entity, const BattleUnitComponent& unit)
		{
			if (unit.State != BattleState::Fallen)
				return;
			// Another sets out in the step it fell, so the armies keep their strength; the body lies a while longer.
			if (unit.Timer == 0.0f)
				replacements.push_back({ entity, {}, world.GetRef(entity) });
			else if (unit.Timer >= battle->FallenSeconds)
				context.Commands.Destroy(world.GetRef(entity));
		});
		if (replacements.empty())
			return;
		// New units get their persistent IDs in this order, and a view's is not the same on every run.
		std::ranges::sort(replacements, {}, [](const Replacement& item) { return item.OldRef.Id; });
		auto& commands = context.Commands;
		for (auto& [old, created, oldRef] : replacements)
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
			// The company gives it a place at its back (BattleFormationSystem).
			unit.Place = BattleUnitComponent::NoPlace;
			unit.Marching = true;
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
			// The sword and the shield are held on joints.
			std::optional<ECS::JointAttachmentComponent> Held;
		};
		static std::vector<Part> parts;
		parts.clear();
		// The meshes are children, the body's and what it holds; one pass finds those of all the fallen.
		world.View<const ECS::ParentComponent, const ECS::StaticMeshComponent, const ECS::MaterialComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::ParentComponent& parent, const ECS::StaticMeshComponent& mesh, const ECS::MaterialComponent& material,
				const ECS::TransformComponent& transform)
			{
				// Every unit's meshes pass by, so the fallen are found by ID, in the order sorted above.
				const auto of = std::ranges::lower_bound(replacements, parent.Parent.Id, {},
					[](const Replacement& item) { return item.OldRef.Id; });
				if (of != replacements.end() && of->OldRef == parent.Parent && !of->New.IsNull())
				{
					const auto* held = world.TryGet<const ECS::JointAttachmentComponent>(entity);
					parts.push_back({ world.GetRef(entity).Id, of->New, mesh, material, transform,
						held ? std::optional(*held) : std::nullopt });
				}
			});
		std::ranges::sort(parts, {}, &Part::Id);
		for (const auto& part : parts)
		{
			const auto child = commands.Create();
			commands.Add(child, part.Transform);
			commands.Add(child, part.Mesh);
			commands.Add(child, part.Material);
			if (part.Held)
				commands.Add(child, *part.Held);
			commands.SetParent(child, part.Parent);
		}
	}
}
