// The Characters scene (docs/CharactersDesign.md): Knights that play an animation graph. Game code only moves them and
// says how fast they go, whether they are in the air, and when they strike, dodge or are hit; the graph
// (Content/Animation/Knight.ravenanim) chooses the clips, moves them through a dodge, and says when a foot lands.
//
// Each holds a sword on the joint of its right hand and a shield on the left (JointAttachmentComponent). What a sword can
// hit of a Knight is the one capsule it walks with, as wide as its helmet. The sword's collider is asked which capsules it
// touches at the moment the graph says the blow lands, and at no other.
//
// One walks a round by itself, two practise on each other, and the arrow keys walk the fourth: the right Shift key runs,
// F swings, C dodges and H is a hit.

#include "SampleSystems.hpp"

#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Math/SimulationMath.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace Samples
{
	namespace
	{
		constexpr float HalfTurn = std::numbers::pi_v<float>;
		// Metres a second.
		constexpr float WalkSpeed = 1.6f, RunSpeed = 4.0f, BackSpeed = 0.85f;
		// How much of its speed a Knight gains in a second.
		constexpr float Acceleration = 8.0f;
		// Radians a second a Knight turns.
		constexpr float TurnSpeed = 10.0f;
		// The round: seconds it stands, walks and runs in turn, and between two swings and two dodges.
		constexpr float Stands = 2.0f, WalksUntil = 8.0f, RoundTime = 14.0f, SwingEvery = 3.5f, DodgeEvery = 5.0f;
		// One that practises: seconds after its step in begins until it swings, and until it steps back.
		constexpr float SwingsAfter = 0.45f, BackAfter = 1.05f;
		// How fast it slows down where it wants to stand: metres a second for each metre left.
		constexpr float Settling = 5.0f;

		bool Practises(const CharacterComponent& character)
		{
			return Dot(character.StepIn, character.StepIn) > 0.0f;
		}

		// Seconds since the last step in of a Knight that practises.
		float Beat(float clock)
		{
			return clock - std::floor(clock / SwingEvery) * SwingEvery;
		}

		// Where the Knight that practises wants to go: in for its blow, and back.
		Vec3 ForBlow(const CharacterComponent& character, Vec3 position)
		{
			const float beat = Beat(character.Clock);
			const Vec3 place = beat < BackAfter ? character.Center + character.StepIn : character.Center;
			const Vec3 left{ place.X - position.X, place.Y - position.Y, 0.0f };
			const float distance = std::sqrt(Dot(left, left)), most = beat < BackAfter ? WalkSpeed : BackSpeed;
			return distance * Settling > most ? left * (most / distance) : left * Settling;
		}

		// Where the Knight that walks by itself wants to go: along its circle, standing, walking and running in turn.
		Vec3 AlongRound(const CharacterComponent& character, Vec3 position)
		{
			const float speed = character.Clock < Stands ? 0.0f : character.Clock < WalksUntil ? WalkSpeed : RunSpeed;
			const Vec3 out{ position.X - character.Center.X, position.Y - character.Center.Y, 0.0f };
			const float distance = std::sqrt(Dot(out, out));
			if (character.Radius <= 0.0f || distance < 0.01f)
				return {};
			// Counterclockwise, and back to the circle when it is off it.
			const Vec3 around{ -out.Y / distance, out.X / distance, 0.0f };
			const Vec3 wanted = around + out * ((character.Radius - distance) / distance);
			return Normalize(wanted) * speed;
		}

		Vec3 Steered(const InputActions& actions)
		{
			const Vec3 wanted{ actions.GetAxis(CharacterX), actions.GetAxis(CharacterY), 0.0f };
			const float length2 = Dot(wanted, wanted);
			return length2 > 0.0f ? wanted * ((actions.IsDown(CharacterRun) ? RunSpeed : WalkSpeed) / std::sqrt(length2)) : Vec3{};
		}

		// Toward `way`, or back when it is nothing. The Knight keeps facing as it does.
		void Dodge(ECS::AnimationGraphComponent& graph, Vec3 way, float heading)
		{
			// A model faces -Y unturned, with +X to its left.
			const Vec3 front{ SimulationMath::Sin(heading), -SimulationMath::Cos(heading), 0.0f };
			const Vec3 left{ -front.Y, front.X, 0.0f };
			const float length = std::sqrt(Dot(way, way));
			Set(graph, "ahead", length > 0.0f ? Dot(way, front) / length : -1.0f);
			Set(graph, "side", length > 0.0f ? Dot(way, left) / length : 0.0f);
			Fire(graph, "dodge");
		}
	}

	void CharacterSystem(SystemContext& context)
	{
		const float delta = Delta(context);
		if (delta <= 0.0f)
			return;
		context.World.View<CharacterComponent, ECS::MoverComponent, ECS::AnimationGraphComponent, ECS::TransformComponent>().Each(
			[&](ECS::Entity, CharacterComponent& character, ECS::MoverComponent& mover, ECS::AnimationGraphComponent& graph,
				ECS::TransformComponent& transform)
			{
				const float before = character.Clock;
				character.Clock = before + delta < RoundTime ? before + delta : 0.0f;
				const Vec3 wanted = character.Steered ? Steered(context.Actions) :
					Practises(character) ? ForBlow(character, transform.Position) : AlongRound(character, transform.Position);
				// It speeds up and slows down rather than starting at once.
				const Vec3 change = wanted - mover.DesiredVelocity;
				const float size = std::sqrt(Dot(change, change)), most = Acceleration * delta;
				mover.DesiredVelocity = size > most ? mover.DesiredVelocity + change * (most / size) : wanted;

				// A model faces -Y unturned. A dodge keeps the way it faces, and so does one that practises.
				if (Dot(wanted, wanted) > 0.01f && !InState(graph, "Dodge") && !Practises(character))
				{
					const float left = std::remainder(SimulationMath::Atan2(wanted.Y, wanted.X) + 0.5f * HalfTurn -
						transform.Rotation.Z, 2.0f * HalfTurn);
					transform.Rotation.Z = std::remainder(transform.Rotation.Z +
						std::clamp(left, -TurnSpeed * delta, TurnSpeed * delta), 2.0f * HalfTurn);
				}

				const Vec3 over{ mover.Velocity.X, mover.Velocity.Y, 0.0f };
				const float speed = std::sqrt(Dot(over, over));
				Set(graph, "speed", Dot(over, character.StepIn) < 0.0f ? -speed : speed);
				Set(graph, "airborne", mover.Ground == ECS::MoverGround::InAir);
				const auto turn = [&](float every) { return std::floor(before / every) != std::floor(character.Clock / every); };
				if (character.Steered ? context.Actions.WasPressed(CharacterSwing) : Practises(character) ?
					Beat(before) < SwingsAfter && Beat(character.Clock) >= SwingsAfter : turn(SwingEvery))
					Fire(graph, "attack");
				if (character.Steered && context.Actions.WasPressed(CharacterDodge))
					Dodge(graph, wanted, transform.Rotation.Z);
				else if (!character.Steered && !Practises(character) && turn(DodgeEvery) && speed > 0.0f)
				{
					// Out of its round to the left while it walks, and to the right while it runs.
					const Vec3 left{ -wanted.Y, wanted.X, 0.0f };
					Dodge(graph, left * (character.Clock < WalksUntil ? 1.0f : -1.0f), transform.Rotation.Z);
				}
				if (character.Steered && context.Actions.WasPressed(CharacterHit))
					Fire(graph, "hit");
			});
	}

	namespace
	{
		// Whoever the sword touches flinches, once however much of it is touched.
		void Strike(SystemContext& context, ECS::Entity knight, const CharacterComponent& character)
		{
			const auto sword = context.World.Resolve(character.Sword);
			if (sword.IsNull())
				return;
			std::vector<ECS::Entity> struck;
			for (const auto entity : context.Physics.Overlap(sword, 1u << HitLayer))
			{
				if (entity == knight || std::ranges::find(struck, entity) != struck.end())
					continue;
				struck.push_back(entity);
				auto* graph = context.World.TryGet<ECS::AnimationGraphComponent>(entity);
				if (!graph)
					continue;
				Fire(*graph, "hit");
				if (character.HitSound.IsValid())
					if (const auto* place = context.World.TryGet<const ECS::TransformComponent>(entity))
						context.Services.PlaySound(character.HitSound, { place->Position });
			}
		}
	}

	// What the graph's clips say on their exact frames, one step later.
	void CharacterEventSystem(SystemContext& context)
	{
		for (const auto& event : context.Animation.GetEvents())
		{
			const auto entity = context.World.Resolve(event.Entity);
			const auto* character = context.World.TryGet<const CharacterComponent>(entity);
			const auto* transform = context.World.TryGet<const ECS::TransformComponent>(entity);
			if (!character || !transform)
				continue;
			const auto& sound = event.Name == "step" ? character->StepSound : event.Name == "blow" ? character->SwingSound :
				AssetRef<SoundAsset>{};
			if (sound.IsValid())
				context.Services.PlaySound(sound, { transform->Position });
			if (event.Name == "blow")
				Strike(context, entity, *character);
		}
	}

	// The arrow keys belong to the orbit camera in scenes without a Knight to walk.
	void CharacterControlSystem(SystemContext& context)
	{
		const bool playing = !First<CharacterComponent>(context.World).IsNull();
		if (context.Actions.IsContextActive(CharacterContext) != playing)
			context.Actions.SetContextActive(CharacterContext, playing);
	}
}
