// The Battle scene's units (fixed step; docs/CrowdsDesign.md, CR7 and section 19): each finds an enemy, runs to it, strikes,
// and flinches, falls or strikes back. On the march a unit fights what it meets; at its place in a company that holds its
// ground, only enemies near that place, and it goes back to it after. The second rank strikes past the first, and the
// outer files of a company in a fight reach farther, onto the enemy's side. The engine moves the units and finds the
// enemies, many at once; the rules are here.

#include "SampleSystems.hpp"

#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Math/SimulationMath.hpp"
#include "Raven/Scene/SceneCommands.hpp"

#include <algorithm>
#include <numbers>
#include <utility>
#include <vector>

namespace Samples
{
	namespace
	{
		// A unit looks for the nearest enemy once in this many steps, and for one in reach whenever it has none.
		constexpr std::uint64_t LookEvery = 8;
		// A unit goes on fighting an enemy this much farther away than it can strike.
		constexpr float ReachSlack = 0.3f;
		// How fast it still comes near when almost in reach, and how much faster for each metre farther away.
		constexpr float LeastApproach = 0.2f, Easing = 4.0f;
		// Seconds between two blows.
		constexpr float LeastRest = 0.15f, MostRest = 0.9f;
		// How often a hit unit that is not striking flinches.
		constexpr float FlinchShare = 0.5f;
		// Seconds a walk, run or stand is kept, so that a unit in a crush does not flicker between them.
		constexpr float KeepClip = 0.25f;
		// Metres a second from which a unit walks and runs.
		constexpr float Walks = 0.35f, Runs = 2.4f;
		// Radians a second a unit turns, and the difference it leaves alone.
		constexpr float TurnSpeed = 9.0f, TurnSlack = 0.02f;
		// A unit nearly still this near its place, in metres, faces the company's front: past the crowd's 0.75 m before
		// an arrived unit walks back, so one pushed aside before it arrived does too.
		constexpr float FaceFrontWithin = 1.0f;
		// How far from its place a unit holding its ground goes after an enemy, in metres; in the outer files of a company
		// that is fighting, how far those reach onto the enemy's side; and how many files are outer on each side.
		constexpr float Leash = 5.0f, WingLeash = 12.0f;
		constexpr std::uint16_t WingFiles = 2;
		// How much farther the second rank strikes, past the man in front: with a longer hold on the weapon.
		constexpr float SecondRankReach = 1.1f;

		std::size_t CompanyKey(const BattleUnitComponent& unit) { return std::size_t{ unit.Company } * 2 + unit.Army; }

		bool Holds(const BattleUnitComponent& unit)
		{
			return !unit.Marching && unit.Stance == BattleStance::Guard;
		}

		bool InWing(const BattleUnitComponent& unit)
		{
			if (unit.Place == BattleUnitComponent::NoPlace)
				return false;
			const auto file = unit.Place % std::max<std::uint16_t>(unit.Wide, 1);
			return file < WingFiles || file + WingFiles >= unit.Wide;
		}

		float ReachOf(const BattleComponent& battle, const BattleUnitComponent& unit)
		{
			const bool second = unit.Place != BattleUnitComponent::NoPlace && unit.Place / std::max<std::uint16_t>(unit.Wide, 1) == 1;
			return battle.Reach + (second ? SecondRankReach : 0.0f);
		}

		struct Blow
		{
			std::uint64_t Victim = 0;
			std::uint64_t Striker = 0;
			ECS::Entity Target;
			float Damage = 0.0f;
		};

		template<typename Clips>
		AssetRef<AnimationAsset> Pick(const Clips& clips, std::uint32_t& random)
		{
			return clips[std::min(static_cast<std::size_t>(NextRandom(random) * static_cast<float>(clips.size())), clips.size() - 1)];
		}

		void Play(ECS::AnimatorComponent& animator, AssetRef<AnimationAsset> clip, bool loop)
		{
			ECS::PlayClip(animator, clip);
			animator.Loop = loop;
		}

		bool Plays(const ECS::AnimatorComponent& animator, std::span<const AssetRef<AnimationAsset>> clips)
		{
			return std::ranges::any_of(clips, [&](const auto& clip) { return clip.Id == animator.Clip.Id; });
		}

		// The clip for how fast it goes.
		void PlayMovement(const BattleComponent& battle, BattleUnitComponent& unit, ECS::AnimatorComponent& animator, Vec3 velocity)
		{
			const float speed2 = velocity.X * velocity.X + velocity.Y * velocity.Y;
			const auto& clips = speed2 > Runs * Runs ? battle.Runs : speed2 > Walks * Walks ? battle.Walks : battle.Idles;
			if (animator.Loop && Plays(animator, clips))
				return;
			// A blow or a flinch is over at once; a movement is kept for a moment.
			if (animator.Loop && unit.Timer > 0.0f && animator.Time < KeepClip)
				return;
			Play(animator, Pick(clips, unit.Random), true);
			// Units that start together do not walk in step.
			animator.Time = animator.PreviousTime = NextRandom(unit.Random) * 0.5f;
		}

		// Turns toward a direction; a model faces -Y unturned. The transform is written only when it turns.
		void Turn(const SceneAccess& world, ECS::Entity entity, const ECS::TransformComponent& transform, Vec3 toward, float delta)
		{
			constexpr float HalfTurn = std::numbers::pi_v<float>;
			if (toward.X * toward.X + toward.Y * toward.Y < 1.0e-4f)
				return;
			const float wanted = SimulationMath::Atan2(toward.Y, toward.X) + 0.5f * HalfTurn;
			const float left = std::remainder(wanted - transform.Rotation.Z, 2.0f * HalfTurn);
			if (std::abs(left) < TurnSlack)
				return;
			const float most = TurnSpeed * delta;
			const float turned = std::remainder(transform.Rotation.Z + std::clamp(left, -most, most), 2.0f * HalfTurn);
			world.TryGet<ECS::TransformComponent>(entity)->Rotation.Z = turned;
		}

		// Tells the mover where to go: to its goal, straight at an enemy, or nowhere.
		void Steer(const SceneAccess& world, ECS::Entity entity, const ECS::MoverComponent& mover, bool toGoal, Vec3 velocity, float speed)
		{
			if (const auto* goal = world.TryGet<const ECS::MoverGoalComponent>(entity); goal && goal->Active != toGoal)
				world.TryGet<ECS::MoverGoalComponent>(entity)->Active = toGoal;
			if (mover.DesiredVelocity.X == velocity.X && mover.DesiredVelocity.Y == velocity.Y && mover.MaxSpeed == speed)
				return;
			auto& written = *world.TryGet<ECS::MoverComponent>(entity);
			written.DesiredVelocity = velocity;
			written.MaxSpeed = speed;
		}

		// What every unit of one step reads: the scene, the battle's settings, the companies with a unit that fought an
		// enemy in the last step, and the step's seconds.
		struct UnitStep
		{
			const SceneAccess& World;
			const BattleComponent& Battle;
			const std::vector<std::uint8_t>& Fighting;
			float Delta = 0.0f;
		};

		// Where a unit looks for enemies from, and how far: around its place while it holds it, else around itself.
		std::pair<Vec3, float> Watch(const UnitStep& step, const BattleUnitComponent& unit, const ECS::TransformComponent& transform,
			const ECS::MoverGoalComponent* goal)
		{
			if (!goal || !Holds(unit))
				return { transform.Position, step.Battle.Sight };
			const bool inFight = CompanyKey(unit) < step.Fighting.size() && step.Fighting[CompanyKey(unit)] != 0;
			return { goal->Goal + goal->Offset, InWing(unit) && inFight ? WingLeash : Leash };
		}

		// Marks the companies with a unit that has an enemy.
		void FindFighting(const SceneAccess& world, std::vector<std::uint8_t>& fighting)
		{
			fighting.clear();
			world.View<const BattleUnitComponent>().Each([&](ECS::Entity, const BattleUnitComponent& unit)
			{
				if (unit.Target.IsNull() || unit.State == BattleState::Fallen)
					return;
				if (CompanyKey(unit) >= fighting.size())
					fighting.resize(CompanyKey(unit) + 1, 0);
				fighting[CompanyKey(unit)] = 1;
			});
		}

		// The units whose turn it is look for the nearest enemy, all in one search.
		void FindEnemies(SystemContext& context, const UnitStep& step)
		{
			// Kept between steps for their memory alone.
			static std::vector<UnitSearch> searches;
			static std::vector<ECS::Entity> searching;
			searches.clear();
			searching.clear();
			const auto& world = step.World;
			const auto tick = context.Stream.GetTick();
			world.View<const BattleUnitComponent, const ECS::TransformComponent>().Each(
				[&](ECS::Entity entity, const BattleUnitComponent& unit, const ECS::TransformComponent& transform)
				{
					// Company and place seldom change, unlike the random numbers.
					if (unit.State != BattleState::Ready || (unit.Company * 7u + unit.Place + tick) % LookEvery != 0)
						return;
					const auto [from, range] = Watch(step, unit, transform, world.TryGet<const ECS::MoverGoalComponent>(entity));
					searches.push_back({ from, range, 1u << (2 - unit.Army), entity });
					searching.push_back(entity);
				});
			const auto nearest = context.Physics.FindNearestUnits(searches);
			for (std::size_t index = 0; index < searching.size(); ++index)
				world.TryGet<BattleUnitComponent>(searching[index])->Target = nearest[index].Entity;
		}

		// A ready unit strikes an enemy in reach, runs at one farther off, or keeps its place. Facing: the enemy, else the
		// company's front at its place or still beside it (one pushed aside and held there by the others would otherwise
		// face where it was pushed; docs/CrowdsDesign.md, section 22), else its way while walking in.
		void Move(const UnitStep& step, ECS::Entity entity, BattleUnitComponent& unit, ECS::AnimatorComponent& animator,
			const ECS::TransformComponent& transform, const BattleUnitComponent* enemy, Vec3 toward, float distance)
		{
			const auto& world = step.World;
			const auto& battle = step.Battle;
			const auto* mover = world.TryGet<const ECS::MoverComponent>(entity);
			if (!mover)
				return;
			const float reach = ReachOf(battle, unit);
			if (enemy && distance <= reach)
			{
				Steer(world, entity, *mover, false, {}, battle.RunSpeed);
				Turn(world, entity, transform, toward, step.Delta);
				if (unit.Timer <= 0.0f)
				{
					unit.State = BattleState::Strikes;
					Play(animator, battle.Attack, false);
					return;
				}
			}
			else if (enemy)
			{
				// Slower over the last metre, or it would run into the enemy before it can stop.
				const float speed = std::min(battle.RunSpeed, LeastApproach + Easing * (distance - reach));
				Steer(world, entity, *mover, false, toward * (speed / distance), battle.RunSpeed);
				Turn(world, entity, transform, toward, step.Delta);
			}
			else
			{
				Steer(world, entity, *mover, true, {}, battle.WalkSpeed);
				const auto* goal = world.TryGet<const ECS::MoverGoalComponent>(entity);
				const float speed2 = mover->Velocity.X * mover->Velocity.X + mover->Velocity.Y * mover->Velocity.Y;
				if (goal && (goal->Arrived || (goal->Remaining >= 0.0f && goal->Remaining < FaceFrontWithin &&
					speed2 < Walks * Walks)))
					Turn(world, entity, transform, { unit.FacingX, unit.FacingY, 0.0f }, step.Delta);
				else
					Turn(world, entity, transform, mover->Velocity, step.Delta);
			}
			PlayMovement(battle, unit, animator, mover->Velocity);
		}

		// One unit's step: it lets go of an enemy too far off, lands or finishes a blow or a flinch, then moves.
		void Act(const UnitStep& step, std::vector<Blow>& blows, ECS::Entity entity, BattleUnitComponent& unit,
			ECS::AnimatorComponent& animator, const ECS::TransformComponent& transform)
		{
			const auto& world = step.World;
			const auto& battle = step.Battle;
			if (unit.State == BattleState::Fallen)
			{
				unit.Timer += step.Delta;
				return;
			}
			unit.Timer -= step.Delta;
			const auto* goal = world.TryGet<const ECS::MoverGoalComponent>(entity);
			// Once at its place, a company's unit holds it from then on.
			if (unit.Marching && goal && goal->Arrived)
				unit.Marching = false;
			const auto* enemy = world.TryGet<const BattleUnitComponent>(unit.Target);
			const auto* enemyPlace = world.TryGet<const ECS::TransformComponent>(unit.Target);
			if (enemy && enemyPlace && goal && Holds(unit))
			{
				// An enemy that drew it too far from its place is let go, and the unit goes back.
				const auto [from, range] = Watch(step, unit, transform, goal);
				const Vec3 away = enemyPlace->Position - from;
				if (away.X * away.X + away.Y * away.Y > (range + ReachSlack) * (range + ReachSlack))
					enemy = nullptr;
			}
			if (!enemy || !enemyPlace || enemy->Health <= 0.0f)
			{
				unit.Target = {};
				enemy = nullptr;
			}
			const float reach = ReachOf(battle, unit);
			const Vec3 toward = enemy ? enemyPlace->Position - transform.Position : Vec3{};
			const float distance = SimulationMath::Sqrt(toward.X * toward.X + toward.Y * toward.Y);
			if (unit.State != BattleState::Ready)
			{
				// The blow lands at its moment in the clip, in whichever tier the unit is drawn.
				if (unit.State == BattleState::Strikes && enemy && distance <= reach + ReachSlack &&
					ECS::ClipPassed(animator, battle.BlowAt))
					blows.push_back({ world.GetRef(unit.Target).Id, world.GetRef(entity).Id, unit.Target,
						battle.LeastDamage + (battle.MostDamage - battle.LeastDamage) * NextRandom(unit.Random) });
				if (enemy)
					Turn(world, entity, transform, toward, step.Delta);
				if (!ECS::ClipEnded(animator))
					return;
				unit.State = BattleState::Ready;
				unit.Timer = LeastRest + (MostRest - LeastRest) * NextRandom(unit.Random);
			}
			Move(step, entity, unit, animator, transform, enemy, toward, distance);
		}

		// The blows after everyone has acted, so units that strike each other in one step both land theirs. In the order
		// of their persistent IDs: a view's order is not the same on every run, and the blow that kills is the last one.
		void LandBlows(SystemContext& context, const BattleComponent& battle, std::vector<Blow>& blows)
		{
			const auto& world = context.World;
			std::ranges::sort(blows, {}, [](const Blow& blow) { return std::pair(blow.Victim, blow.Striker); });
			for (const auto& blow : blows)
			{
				auto* unit = world.TryGet<BattleUnitComponent>(blow.Target);
				auto* animator = world.TryGet<ECS::AnimatorComponent>(blow.Target);
				if (!unit || !animator || unit->State == BattleState::Fallen)
					continue;
				unit->Health -= blow.Damage;
				if (unit->Health <= 0.0f)
				{
					unit->State = BattleState::Fallen;
					unit->Timer = 0.0f;
					Play(*animator, Pick(battle.Deaths, unit->Random), false);
					// The body lies in nobody's way.
					context.Commands.Remove<ECS::MoverComponent>(world.GetRef(blow.Target));
				}
				else if (unit->State == BattleState::Ready && NextRandom(unit->Random) < FlinchShare)
				{
					unit->State = BattleState::Flinches;
					if (const auto* mover = world.TryGet<const ECS::MoverComponent>(blow.Target))
						Steer(world, blow.Target, *mover, false, {}, battle.RunSpeed);
					Play(*animator, Pick(battle.Hits, unit->Random), false);
				}
			}
		}
	}

	void BattleUnitSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const float delta = Delta(context);
		const auto* found = world.Single<const BattleComponent>();
		if (!found || delta <= 0.0f)
			return;
		const auto battle = *found;
		// Kept between steps for their memory alone.
		static std::vector<std::vector<Blow>> blowsOfRun;
		static std::vector<Blow> blows;
		static std::vector<std::uint8_t> fighting;
		FindFighting(world, fighting);
		const UnitStep step{ world, battle, fighting, delta };
		FindEnemies(context, step);

		// Every unit acts on its own, many at once: each writes only its own components and reads of the others only
		// what no unit writes here (where they stand, and their health, which only the blows below change).
		const auto units = world.View<BattleUnitComponent, ECS::AnimatorComponent, const ECS::TransformComponent>();
		blowsOfRun.resize(std::max<std::size_t>(blowsOfRun.size(), units.CountRuns()));
		for (auto& run : blowsOfRun)
			run.clear();
		units.EachInParallel(context.Parallel, [&](std::uint32_t run, ECS::Entity entity, BattleUnitComponent& unit,
			ECS::AnimatorComponent& animator, const ECS::TransformComponent& transform)
			{
				Act(step, blowsOfRun[run], entity, unit, animator, transform);
			});
		blows.clear();
		for (const auto& run : blowsOfRun)
			blows.insert(blows.end(), run.begin(), run.end());
		LandBlows(context, battle, blows);
	}
}
