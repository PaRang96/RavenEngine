#include "Animation/Animators.hpp"

#include "Animation/JointView.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace Raven
{
	namespace
	{
		std::shared_ptr<const AnimationClip> FindClip(const Scene& scene, AssetId id)
		{
			if (!id.IsValid())
				return nullptr;
			const auto* lease = scene.FindAsset(id);
			return lease ? lease->GetAnimation() : nullptr;
		}

		// One character's work for the frame, gathered on the frame thread and posed on a worker.
		struct Job
		{
			ECS::Entity Entity;
			std::shared_ptr<const ModelSkeleton> Skeleton;
			std::shared_ptr<const AnimationClip> Clip;
			const ClipBinding* Binding = nullptr;
			float Time = 0.0f;
			std::shared_ptr<const AnimationClip> FadeFrom;
			const ClipBinding* FadeBinding = nullptr;
			float FadeTime = 0.0f;
			// How much of Clip shows over FadeFrom.
			float Weight = 1.0f;
		};
	}

	float AdvanceClipTime(float time, float seconds, float duration, bool loop) noexcept
	{
		if (!(duration > 0.0f))
			return 0.0f;
		const float moved = time + seconds;
		if (!loop)
			return std::clamp(moved, 0.0f, duration);
		const float wrapped = std::fmod(moved, duration);
		return wrapped < 0.0f ? wrapped + duration : wrapped;
	}

	void StepAnimators(Scene& scene, ECS::Registry& registry, float seconds)
	{
		registry.View<ECS::AnimatorComponent>().Each([&](ECS::Entity entity, ECS::AnimatorComponent& animator)
		{
			if (!scene.Owns(entity))
				return true;
			if (const auto clip = FindClip(scene, animator.Clip.Id))
				animator.Time = AdvanceClipTime(animator.Time, seconds * animator.Speed, clip->Compressed.Duration(),
					animator.Loop);
			if (animator.FadeFrom.Id.IsValid())
			{
				if (const auto from = FindClip(scene, animator.FadeFrom.Id))
					animator.FadeFromTime = AdvanceClipTime(animator.FadeFromTime, seconds * animator.Speed,
						from->Compressed.Duration(), animator.Loop);
				animator.FadeElapsed += seconds;
				if (animator.FadeElapsed >= animator.FadeLength)
				{
					animator.FadeFrom = {};
					animator.FadeFromTime = animator.FadeElapsed = animator.FadeLength = 0.0f;
				}
			}
			return true;
		});
	}

	const ClipBinding* PoseStore::Bind(const std::shared_ptr<const ModelSkeleton>& skeleton,
		const std::shared_ptr<const AnimationClip>& clip)
	{
		if (!skeleton || !clip)
			return nullptr;
		auto [entry, added] = m_Bindings.try_emplace({ skeleton.get(), clip.get() },
			Binding{ skeleton, clip, std::unexpected(std::string()), false });
		if (added)
		{
			entry->second.Result = BindClip(*skeleton, *clip);
			if (!entry->second.Result)
				Log(LogLevel::Warning, std::format("Animation: {}; the character stands in its rest pose",
					entry->second.Result.error()));
		}
		entry->second.Used = true;
		return entry->second.Result ? &*entry->second.Result : nullptr;
	}

	void PoseStore::Update(const Scene& scene, ECS::Registry& registry, JobSystem* workers, float lag)
	{
		for (auto& [key, binding] : m_Bindings)
			binding.Used = false;
		std::vector<Job> jobs;
		registry.View<const ECS::AnimatorComponent>().Each([&](ECS::Entity entity, const ECS::AnimatorComponent& animator)
		{
			if (!scene.Owns(entity))
				return true;
			const auto* lease = scene.FindAsset(animator.Skeleton.Id);
			auto skeleton = lease ? lease->GetSkeleton() : nullptr;
			if (!skeleton)
				return true;
			Job job;
			job.Entity = entity;
			job.Skeleton = std::move(skeleton);
			// The frame shows the pose `lag` before the last step's.
			if ((job.Clip = FindClip(scene, animator.Clip.Id)))
			{
				job.Binding = Bind(job.Skeleton, job.Clip);
				job.Time = AdvanceClipTime(animator.Time, -lag * animator.Speed, job.Clip->Compressed.Duration(),
					animator.Loop);
			}
			if ((job.FadeFrom = FindClip(scene, animator.FadeFrom.Id)) && animator.FadeLength > 0.0f)
			{
				job.FadeBinding = Bind(job.Skeleton, job.FadeFrom);
				job.FadeTime = AdvanceClipTime(animator.FadeFromTime, -lag * animator.Speed,
					job.FadeFrom->Compressed.Duration(), animator.Loop);
				job.Weight = std::clamp((animator.FadeElapsed - lag) / animator.FadeLength, 0.0f, 1.0f);
			}
			jobs.push_back(std::move(job));
			return true;
		});
		std::erase_if(m_Bindings, [](const auto& entry) { return !entry.second.Used; });

		m_Posed.resize(jobs.size());
		const auto pose = [&](std::uint32_t index) noexcept
		{
			const auto& job = jobs[index];
			const auto& joints = job.Skeleton->Joints;
			std::vector<JointPose> poses(joints.size());
			for (std::size_t joint = 0; joint < joints.size(); ++joint)
				poses[joint] = joints[joint].Rest;
			std::vector<JointPose> scratch(MaxSkeletonJoints);
			if (job.Binding)
				SampleBound(*job.Clip, *job.Binding, job.Time, scratch, poses);
			if (job.FadeBinding && job.Weight < 1.0f)
			{
				std::vector<JointPose> from(joints.size());
				for (std::size_t joint = 0; joint < joints.size(); ++joint)
					from[joint] = joints[joint].Rest;
				SampleBound(*job.FadeFrom, *job.FadeBinding, job.FadeTime, scratch, from);
				BlendPoses(from, poses, job.Weight);
				poses.swap(from);
			}
			auto& posed = m_Posed[index];
			posed.Entity = job.Entity;
			posed.Skeleton = job.Skeleton;
			posed.Joints = JointModelMatrices(*job.Skeleton, poses);
		};
		const auto count = static_cast<std::uint32_t>(jobs.size());
		if (workers)
			workers->ParallelFor(count, pose);
		else
			for (std::uint32_t index = 0; index < count; ++index)
				pose(index);
	}
}
