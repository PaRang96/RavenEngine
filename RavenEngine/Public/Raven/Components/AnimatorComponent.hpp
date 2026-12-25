#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"

namespace Raven::ECS
{
	// A character's skeleton, posed in its entity's space, and the clip it plays (docs/SkeletalAnimationDesign.md, A2).
	// The model's skinned meshes are the entity's own StaticMeshComponent or its children's. The engine advances the
	// times on every fixed step (T9), so gameplay that reads them is deterministic; each frame it samples the pose
	// between the last two steps, as interpolated transforms are drawn. A clip from any model file plays on a skeleton
	// whose joints it names, by name path, with the same rest pose; one that does not is refused with a message and
	// the skeleton stays in its rest pose (decided 2026-12-21, (a)).
	struct AnimatorComponent : Component
	{
		AssetRef<SkeletonAsset> Skeleton;
		// The clip playing; nil for the rest pose.
		AssetRef<AnimationAsset> Clip;
		// Seconds into Clip; wraps at its end when Loop, else stops there.
		float Time = 0.0f;
		// How fast time runs in both clips; 0 holds the pose.
		float Speed = 1.0f;
		bool Loop = true;
		// A crossfade (PlayClip): the clip fading out, its own time, and how far the fade has gone of its length, in
		// seconds. Blending ends, and FadeFrom clears, when FadeElapsed reaches FadeLength.
		AssetRef<AnimationAsset> FadeFrom;
		float FadeFromTime = 0.0f;
		float FadeElapsed = 0.0f;
		float FadeLength = 0.0f;
		// Always posed for itself, smoothly and with its crossfades, however small it is on screen. The engine does that
		// anyway for the characters that are large there; the others share their poses (docs/CrowdsDesign.md, CR3).
		bool Hero = false;

		RAVEN_COMPONENT(Raven::ECS::AnimatorComponent, Skeleton, Clip, Time, Speed, Loop, FadeFrom, FadeFromTime,
			FadeElapsed, FadeLength, Hero);
	};

	// Starts `clip` from its beginning, fading over `fadeSeconds` from what plays now (at once for 0, or when nothing
	// plays). Playing the clip already playing restarts it.
	inline void PlayClip(AnimatorComponent& animator, AssetRef<AnimationAsset> clip, float fadeSeconds = 0.0f) noexcept
	{
		if (fadeSeconds > 0.0f && animator.Clip.Id.IsValid())
		{
			animator.FadeFrom = animator.Clip;
			animator.FadeFromTime = animator.Time;
			animator.FadeElapsed = 0.0f;
			animator.FadeLength = fadeSeconds;
		}
		else
		{
			animator.FadeFrom = {};
			animator.FadeFromTime = animator.FadeElapsed = animator.FadeLength = 0.0f;
		}
		animator.Clip = clip;
		animator.Time = 0.0f;
	}
}
