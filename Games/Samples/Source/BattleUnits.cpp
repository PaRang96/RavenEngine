// The Battle scene's units (fixed step): each plays clips in a random order of its own, as fighting ones would
// (docs/CrowdsDesign.md, CR3). Every change is a cut.

#include "SampleSystems.hpp"

#include "Raven/Components/AnimatorComponent.hpp"

namespace Samples
{
	namespace
	{
		// Xorshift, 0 to 1.
		float Next(std::uint32_t& state)
		{
			state ^= state << 13;
			state ^= state >> 17;
			state ^= state << 5;
			return static_cast<float>(state >> 8) / 16777216.0f;
		}

		template<typename Clips>
		const auto& Pick(const Clips& clips, std::uint32_t& random)
		{
			return clips[std::min(static_cast<std::size_t>(Next(random) * static_cast<float>(clips.size())), clips.size() - 1)];
		}
	}

	void BattleUnitSystem(SystemContext& context)
	{
		// Seconds a clip that goes round is kept, and how often one that plays once follows it.
		constexpr float Shortest = 1.0f, Longest = 5.0f, OnceShare = 0.6f;
		// Seconds one that plays once gets, cut short or held at its end.
		constexpr float OnceSeconds = 1.2f;
		const float delta = Delta(context);
		const auto entity = First<BattleClipsComponent>(context.World);
		if (delta <= 0.0f || entity.IsNull())
			return;
		const auto clips = *context.World.TryGet<const BattleClipsComponent>(entity);
		context.World.View<BattleUnitComponent, ECS::AnimatorComponent>().Each(
			[&](ECS::Entity, BattleUnitComponent& unit, ECS::AnimatorComponent& animator)
			{
				unit.Remaining -= delta;
				if (unit.Remaining > 0.0f)
					return;
				const bool once = animator.Loop && Next(unit.Random) < OnceShare;
				ECS::PlayClip(animator, once ? Pick(clips.Once, unit.Random) : Pick(clips.Rounds, unit.Random));
				animator.Loop = !once;
				unit.Remaining = once ? OnceSeconds : Shortest + (Longest - Shortest) * Next(unit.Random);
			});
	}
}
