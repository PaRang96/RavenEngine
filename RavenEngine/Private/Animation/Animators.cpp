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

		// Characters go to the workers in runs, a few per thread, so that neither one queued job a character nor one
		// slow run decides the frame's wait.
		constexpr std::uint32_t RunsPerThread = 4;
		// Joint poses a run works in: the character's, the clip's own and the crossfade's.
		constexpr std::size_t PosesPerRun = 3 * MaxSkeletonJoints;

		// One character's joint-to-model matrices, in `scratch` (PosesPerRun) without allocating.
		void PoseCharacter(const PoseRequest& request, std::span<JointPose> scratch, std::span<Mat4> joints)
		{
			const auto& skeleton = *request.Skeleton;
			const auto count = skeleton.Joints.size();
			const auto rest = [&skeleton](std::span<JointPose> poses)
			{
				for (std::size_t joint = 0; joint < poses.size(); ++joint)
					poses[joint] = skeleton.Joints[joint].Rest;
			};
			const auto poses = scratch.first(count);
			const auto sampled = scratch.subspan(MaxSkeletonJoints, MaxSkeletonJoints);
			rest(poses);
			if (request.Binding)
				SampleBound(*request.Clip, *request.Binding, request.Time, sampled, poses);
			if (!request.FadeBinding || request.Weight >= 1.0f)
				return JointModelMatrices(skeleton, poses, joints);
			const auto from = scratch.subspan(2 * MaxSkeletonJoints, count);
			rest(from);
			SampleBound(*request.FadeFrom, *request.FadeBinding, request.FadeTime, sampled, from);
			BlendPoses(from, poses, request.Weight);
			JointModelMatrices(skeleton, from, joints);
		}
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
		m_Requests.clear();
		registry.View<const ECS::AnimatorComponent>().Each([&](ECS::Entity entity, const ECS::AnimatorComponent& animator)
		{
			if (!scene.Owns(entity))
				return true;
			const auto* lease = scene.FindAsset(animator.Skeleton.Id);
			auto skeleton = lease ? lease->GetSkeleton() : nullptr;
			if (!skeleton)
				return true;
			PoseRequest job;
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
			m_Requests.push_back(std::move(job));
			return true;
		});
		std::erase_if(m_Bindings, [](const auto& entry) { return !entry.second.Used; });

		Pose(m_Requests, workers);
		// Clips a scene let go of are not kept alive until the next frame.
		m_Requests.clear();
	}

	void PoseStore::Pose(std::span<const PoseRequest> requests, JobSystem* workers)
	{
		const auto count = static_cast<std::uint32_t>(requests.size());
		// Everything grows here, so the workers never allocate.
		m_Posed.resize(count);
		for (std::uint32_t index = 0; index < count; ++index)
		{
			const auto& request = requests[index];
			auto& posed = m_Posed[index];
			posed.Entity = request.Entity;
			posed.Skeleton = request.Skeleton;
			posed.Joints.resize(request.Skeleton->Joints.size());
		}
		const auto runs = std::min(count, workers ? (workers->GetWorkerCount() + 1) * RunsPerThread : 1u);
		if (m_Scratch.size() < runs * PosesPerRun)
			m_Scratch.resize(runs * PosesPerRun);
		const auto pose = [&](std::uint32_t run) noexcept
		{
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * run / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (run + 1) / runs);
			const auto scratch = std::span(m_Scratch).subspan(run * PosesPerRun, PosesPerRun);
			for (auto index = first; index < last; ++index)
				PoseCharacter(requests[index], scratch, m_Posed[index].Joints);
		};
		if (workers)
			workers->ParallelFor(runs, pose);
		else
			for (std::uint32_t run = 0; run < runs; ++run)
				pose(run);
	}
}
