#pragma once

#include "Animation/AnimationClip.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"
#include "Renderer/SkinFrame.hpp"

#include <atomic>
#include <cstdint>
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
	// the step itself, ending when it reaches its length. A clip the scene does not hold yet keeps its time. Each animator
	// is on its own, so the workers share them.
	RAVEN_API void StepAnimators(Scene& scene, ECS::Registry& registry, float seconds, JobSystem* workers = nullptr);

	// What one character plays this frame, times already lagged to the moment it is drawn at. The pointers are to what
	// the caller holds.
	struct PoseRequest
	{
		ECS::Entity Entity;
		const std::shared_ptr<const ModelSkeleton>* Skeleton = nullptr;
		// The clip and its binding to Skeleton; null for the rest pose.
		const AnimationClip* Clip = nullptr;
		const ClipBinding* Binding = nullptr;
		float Time = 0.0f;
		// The clip a crossfade leaves, and how much of Clip shows over it.
		const AnimationClip* FadeFrom = nullptr;
		const ClipBinding* FadeBinding = nullptr;
		float FadeTime = 0.0f;
		float Weight = 1.0f;
	};

	// Which characters have a pose of their own (docs/CrowdsDesign.md, CR3). The others are a crowd: they show the pose
	// their clip has at the last thirtieth of a second, which every character playing it at that moment shares, and
	// change clips with a cut.
	struct PoseTiers
	{
		// A character at least this tall on screen has its own pose; 0 gives every character one.
		float HeroPixels = 250.0f;
		// The most characters that get one, those the game marks (AnimatorComponent::Hero) and then the tallest on
		// screen. The marked ones all do.
		std::uint32_t MaxHeroes = 150;
		// Below this many pixels a crowd pose holds twice as long, 30 a second: the steps no longer show.
		float SmallPixels = 80.0f;
		// Below this many, four times as long.
		float FarPixels = 20.0f;
		// How many of its 1 / SharedRate seconds every crowd pose holds, a power of two: more than one while the poses
		// would not fit in memory (SkinnedMeshes::GetHold).
		std::uint32_t Hold = 1;
	};

	// A pose many characters show at once, kept while its clip is in use.
	struct SharedPose
	{
		// Never reused.
		std::uint64_t Id = 0;
		// Joint-to-model matrices; empty until the pose is first shown.
		std::vector<Mat4> Joints;
	};

	class PoseStore
	{
	public:
		// How many poses a second a crowd shows at most (PoseTiers): with fewer, units near the camera and their shadows
		// visibly move in steps at 60 FPS.
		static constexpr float SharedRate = 60.0f;

		// A posed character: joint-to-model matrices, one per joint of its skeleton, borrowed from the store until the
		// next Update or Pose.
		struct Posed
		{
			ECS::Entity Entity;
			const std::shared_ptr<const ModelSkeleton>* Skeleton = nullptr;
			std::span<const Mat4> Joints;
			// The crowd pose it shows; null for a pose of its own.
			const SharedPose* Shared = nullptr;
			// How far a simpler LOD may stray from the full mesh, in the character's own space.
			float LodError = 0.0f;
		};

		// Samples every animator `scene` owns whose skeleton it holds, `lag` seconds of game time before the last
		// fixed step (between the last two steps, as interpolated transforms are drawn), on `workers` when given.
		// Characters whose clips are not loaded or are refused stand in their rest pose. `view` is the camera that
		// decides who is a hero.
		RAVEN_API void Update(const Scene& scene, ECS::Registry& registry, JobSystem* workers, float lag, const PoseTiers& tiers,
			const DrawnView& view);
		// Gives exactly these characters a pose of their own, in their order.
		RAVEN_API void Pose(std::span<const PoseRequest> requests, JobSystem* workers);
		std::span<const Posed> GetPosed() const noexcept { return m_Posed; }
		// The binding of a clip to a skeleton, made once while the pair is in use; a refusal is logged once.
		RAVEN_API const ClipBinding* Bind(const std::shared_ptr<const ModelSkeleton>& skeleton,
			const std::shared_ptr<const AnimationClip>& clip);

	private:
		// A skeleton with a clip, or alone for its rest pose.
		struct Binding
		{
			// Kept, so that a reloaded clip or skeleton never reuses a cached address.
			std::shared_ptr<const ModelSkeleton> Skeleton;
			std::shared_ptr<const AnimationClip> Clip;
			std::expected<ClipBinding, std::string> Result;
			// The frame it was last found in; the workers say so too.
			std::atomic<std::uint64_t> LastUsed = 0;
			// The longest side of the box the skeleton's joints rest in: about how large the character is.
			float Size = 0.0f;
			// The crowd's poses, one per 1 / SharedRate seconds of the clip, made when first shown.
			std::vector<std::unique_ptr<SharedPose>> Shared;
		};
		// A character of the frame before it is posed.
		struct Character
		{
			const ECS::AnimatorComponent* Animator = nullptr;
			// Its Skeleton is null for one that is not posed: another scene's, or before its skeleton is loaded.
			PoseRequest Request;
			const std::shared_ptr<const AnimationClip>* Clip = nullptr;
			const std::shared_ptr<const AnimationClip>* FadeFrom = nullptr;
			Binding* Bound = nullptr;
			Binding* FadeBound = nullptr;
			float Pixels = 0.0f;
			float LodError = 0.0f;
			bool Hero = false;
		};
		// One pose to sample.
		struct Job
		{
			const PoseRequest* Request = nullptr;
			std::span<Mat4> Joints;
		};

		Binding& Find(const std::shared_ptr<const ModelSkeleton>& skeleton, const std::shared_ptr<const AnimationClip>& clip);
		// Fills in a character that names its entity and animator, reading only: the workers run it. False when a pair
		// it plays has no binding yet.
		bool Look(const Scene& scene, Character& character) noexcept;
		// What a bound character shows, and how large it is on screen.
		static void Describe(const ECS::Registry& registry, float lag, const DrawnView& view, Character& character) noexcept;
		// Marks the characters that get a pose of their own.
		void ChooseHeroes(const PoseTiers& tiers);
		// The crowd pose a character shows, asking for it to be sampled the first time.
		const SharedPose& Share(const Character& character, const PoseTiers& tiers);
		void Sample(JobSystem* workers);

		// Kept between frames, so a steady scene allocates nothing (docs/CodingRules.md, rule 8).
		std::vector<Character> m_Characters;
		std::vector<float> m_Tall;
		std::vector<PoseRequest> m_NewShared;
		std::vector<std::span<Mat4>> m_NewJoints;
		std::vector<Job> m_Jobs;
		std::vector<JointPose> m_Scratch;
		std::vector<Mat4> m_Joints;
		std::vector<Posed> m_Posed;
		std::map<std::pair<const ModelSkeleton*, const AnimationClip*>, Binding> m_Bindings;
		std::uint64_t m_Frame = 0;
		std::uint64_t m_NextPose = 1;
	};
}
