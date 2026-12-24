#pragma once

#include "Animation/AnimationClip.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"

#include <expected>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	class JobSystem;
	class Scene;
	namespace ECS
	{
		class Registry;
		struct AnimatorComponent;
	}

	// The animation runtime's two halves (docs/SkeletalAnimationDesign.md, A2, T9, T10): StepAnimators moves every
	// animator's times on the fixed tick, and a PoseStore samples their poses once a frame on the workers.

	// `time` moved by `seconds` within a clip `duration` long: wrapped when `loop`, else held at either end.
	RAVEN_API float AdvanceClipTime(float time, float seconds, float duration, bool loop) noexcept;

	// One fixed step of `seconds` for every animator `scene` owns: both clips' times move by Speed, and a crossfade by
	// the step itself, ending when it reaches its length. A clip the scene does not hold yet keeps its time.
	RAVEN_API void StepAnimators(Scene& scene, ECS::Registry& registry, float seconds);

	// What one character plays this frame, times already lagged to the moment it is drawn at.
	struct PoseRequest
	{
		ECS::Entity Entity;
		std::shared_ptr<const ModelSkeleton> Skeleton;
		// The clip and its binding to Skeleton; null for the rest pose.
		std::shared_ptr<const AnimationClip> Clip;
		const ClipBinding* Binding = nullptr;
		float Time = 0.0f;
		// The clip a crossfade leaves, and how much of Clip shows over it.
		std::shared_ptr<const AnimationClip> FadeFrom;
		const ClipBinding* FadeBinding = nullptr;
		float FadeTime = 0.0f;
		float Weight = 1.0f;
	};

	class PoseStore
	{
	public:
		// A posed character: joint-to-model matrices, one per joint of its skeleton.
		struct Posed
		{
			ECS::Entity Entity;
			std::shared_ptr<const ModelSkeleton> Skeleton;
			std::vector<Mat4> Joints;
		};

		// Samples every animator `scene` owns whose skeleton it holds, `lag` seconds of game time before the last
		// fixed step (between the last two steps, as interpolated transforms are drawn), on `workers` when given.
		// Characters whose clips are not loaded or are refused stand in their rest pose.
		RAVEN_API void Update(const Scene& scene, ECS::Registry& registry, JobSystem* workers, float lag);
		// Poses exactly these characters, in their order; Update gathers a scene's and calls it.
		RAVEN_API void Pose(std::span<const PoseRequest> requests, JobSystem* workers);
		std::span<const Posed> GetPosed() const noexcept { return m_Posed; }
		// The binding of a clip to a skeleton, made once while the pair is in use; a refusal is logged once.
		RAVEN_API const ClipBinding* Bind(const std::shared_ptr<const ModelSkeleton>& skeleton,
			const std::shared_ptr<const AnimationClip>& clip);

	private:
		struct Binding
		{
			// Kept, so that a reloaded clip or skeleton never reuses a cached address.
			std::shared_ptr<const ModelSkeleton> Skeleton;
			std::shared_ptr<const AnimationClip> Clip;
			std::expected<ClipBinding, std::string> Result;
			bool Used = false;
		};

		// Kept between frames, so a steady scene allocates nothing (docs/CodingRules.md, rule 8).
		std::vector<PoseRequest> m_Requests;
		std::vector<JointPose> m_Scratch;
		std::vector<Posed> m_Posed;
		std::map<std::pair<const ModelSkeleton*, const AnimationClip*>, Binding> m_Bindings;
	};
}
