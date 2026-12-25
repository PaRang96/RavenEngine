#include "Animation/Animators.hpp"

#include "Animation/JointView.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>

namespace Raven
{
	namespace
	{
		const std::shared_ptr<const AnimationClip>& FindClip(const Scene& scene, AssetId id) noexcept
		{
			static const std::shared_ptr<const AnimationClip> none;
			const auto* lease = id.IsValid() ? scene.FindAsset(id) : nullptr;
			return lease ? lease->GetAnimation() : none;
		}

		// Characters go to the workers in runs, a few per thread, so that neither one queued job a character nor one
		// slow run decides the frame's wait.
		constexpr std::uint32_t RunsPerThread = 4;
		// Joint poses a run works in: the character's, the clip's own and the crossfade's.
		constexpr std::size_t PosesPerRun = 3 * MaxSkeletonJoints;

		// One character's joint-to-model matrices, in `scratch` (PosesPerRun) without allocating.
		void PoseCharacter(const PoseRequest& request, std::span<JointPose> scratch, std::span<Mat4> joints)
		{
			const auto& skeleton = **request.Skeleton;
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

		// Frames a clip nobody plays keeps its binding and its crowd's poses, so a clip that comes and goes costs once.
		constexpr std::uint64_t KeptFrames = 600;

		float RestSize(const ModelSkeleton& skeleton)
		{
			std::vector<JointPose> rest;
			for (const auto& joint : skeleton.Joints)
				rest.push_back(joint.Rest);
			std::array<float, 3> low{}, high{};
			bool first = true;
			for (const auto& matrix : JointModelMatrices(skeleton, rest))
			{
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					low[axis] = first ? matrix(axis, 3) : std::min(low[axis], matrix(axis, 3));
					high[axis] = first ? matrix(axis, 3) : std::max(high[axis], matrix(axis, 3));
				}
				first = false;
			}
			return std::max({ high[0] - low[0], high[1] - low[1], high[2] - low[2] });
		}

		// How many pixels tall a character `size` long is in `view`, and how far its meshes may stray from their full
		// ones there, in its own space.
		void Measure(const Mat4& world, float size, const DrawnView& view, float& pixels, float& lodError) noexcept
		{
			// Between two frames a character may come nearer than the last one drew it.
			constexpr float ErrorMargin = 0.8f;
			float scale2 = 0.0f;
			for (std::size_t column = 0; column < 3; ++column)
				scale2 = std::max(scale2, world(0, column) * world(0, column) + world(1, column) * world(1, column) +
					world(2, column) * world(2, column));
			const float scale = std::sqrt(scale2);
			const Vec3 away{ world(0, 3) - view.Eye.X, world(1, 3) - view.Eye.Y, world(2, 3) - view.Eye.Z };
			// To the character's nearest side, and never nearer than a hand's width.
			const float distance = view.Perspective ? std::max(std::sqrt(Dot(away, away)) - size * scale, 0.1f) : 1.0f;
			const float perMetre = view.PixelsPerMetre * scale / distance;
			pixels = size * perMetre;
			lodError = perMetre > 0.0f ? view.LodError * ErrorMargin / perMetre : std::numeric_limits<float>::max();
		}

		void StepAnimator(const Scene& scene, ECS::AnimatorComponent& animator, float seconds) noexcept
		{
			animator.PreviousTime = animator.Time;
			if (const auto& clip = FindClip(scene, animator.Clip.Id))
				animator.Time = AdvanceClipTime(animator.Time, seconds * animator.Speed, clip->Compressed.Duration(), animator.Loop);
			if (!animator.FadeFrom.Id.IsValid())
				return;
			if (const auto& from = FindClip(scene, animator.FadeFrom.Id))
				animator.FadeFromTime = AdvanceClipTime(animator.FadeFromTime, seconds * animator.Speed,
					from->Compressed.Duration(), animator.Loop);
			animator.FadeElapsed += seconds;
			if (animator.FadeElapsed >= animator.FadeLength)
			{
				animator.FadeFrom = {};
				animator.FadeFromTime = animator.FadeElapsed = animator.FadeLength = 0.0f;
			}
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

	void StepAnimators(Scene& scene, ECS::Registry& registry, float seconds, JobSystem* workers)
	{
		// Animators one worker takes at a time.
		constexpr std::uint32_t Chunk = 512;
		// Kept for its memory alone; the pointers are good until this step's end.
		thread_local std::vector<ECS::AnimatorComponent*> animators;
		animators.clear();
		registry.View<ECS::AnimatorComponent>().Each([&](ECS::Entity entity, ECS::AnimatorComponent& animator)
		{
			if (scene.Owns(entity))
				animators.push_back(&animator);
		});
		const std::span<ECS::AnimatorComponent* const> all = animators;
		const auto step = [&](std::uint32_t chunk) noexcept
		{
			const auto first = std::size_t{ chunk } * Chunk;
			for (auto* animator : all.subspan(first, std::min<std::size_t>(Chunk, all.size() - first)))
				StepAnimator(scene, *animator, seconds);
		};
		const auto chunks = static_cast<std::uint32_t>((all.size() + Chunk - 1) / Chunk);
		if (workers)
			workers->ParallelFor(chunks, step);
		else
			for (std::uint32_t chunk = 0; chunk < chunks; ++chunk)
				step(chunk);
	}

	PoseStore::Binding& PoseStore::Find(const std::shared_ptr<const ModelSkeleton>& skeleton,
		const std::shared_ptr<const AnimationClip>& clip)
	{
		auto [entry, added] = m_Bindings.try_emplace({ skeleton.get(), clip.get() }, skeleton, clip,
			std::unexpected(std::string()));
		auto& binding = entry->second;
		if (added)
		{
			binding.Size = RestSize(*skeleton);
			if (clip && !(binding.Result = BindClip(*skeleton, *clip)))
				Log(LogLevel::Warning, std::format("Animation: {}; the character stands in its rest pose",
					binding.Result.error()));
		}
		binding.LastUsed = m_Frame;
		return binding;
	}

	const ClipBinding* PoseStore::Bind(const std::shared_ptr<const ModelSkeleton>& skeleton,
		const std::shared_ptr<const AnimationClip>& clip)
	{
		if (!skeleton || !clip)
			return nullptr;
		const auto& binding = Find(skeleton, clip);
		return binding.Result ? &*binding.Result : nullptr;
	}

	const SharedPose& PoseStore::Share(const Character& character, const PoseTiers& tiers)
	{
		auto& binding = *character.Bound;
		std::uint32_t frame = 0;
		if (character.Request.Binding)
		{
			// A step's rounding must not hold a pose back by one.
			frame = static_cast<std::uint32_t>(character.Request.Time * SharedRate + 1.0e-3f);
			const auto hold = std::max(tiers.Hold, character.Pixels < tiers.FarPixels ? 4u :
				character.Pixels < tiers.SmallPixels ? 2u : 1u);
			frame &= ~(hold - 1);
		}
		if (frame >= binding.Shared.size())
			binding.Shared.resize(frame + 1);
		auto& pose = binding.Shared[frame];
		if (!pose)
		{
			auto request = character.Request;
			request.Time = static_cast<float>(frame) / SharedRate;
			request.FadeFrom = nullptr;
			request.FadeBinding = nullptr;
			pose = std::make_unique<SharedPose>(m_NextPose++, std::vector<Mat4>((*request.Skeleton)->Joints.size()));
			m_NewJoints.push_back(pose->Joints);
			m_NewShared.push_back(request);
		}
		return *pose;
	}

	bool PoseStore::Look(const Scene& scene, Character& character) noexcept
	{
		const auto& animator = *character.Animator;
		auto& request = character.Request;
		const auto* lease = scene.Owns(request.Entity) ? scene.FindAsset(animator.Skeleton.Id) : nullptr;
		if (!lease || !lease->GetSkeleton())
			return true;
		request.Skeleton = &lease->GetSkeleton();
		character.Clip = &FindClip(scene, animator.Clip.Id);
		character.FadeFrom = &FindClip(scene, animator.FadeFrom.Id);
		const auto find = [this, &request](const std::shared_ptr<const AnimationClip>& clip) -> Binding*
		{
			const auto found = m_Bindings.find({ request.Skeleton->get(), clip.get() });
			if (found == m_Bindings.end())
				return nullptr;
			// Written once a frame, so the workers do not pass the line around.
			if (found->second.LastUsed.load(std::memory_order_relaxed) != m_Frame)
				found->second.LastUsed.store(m_Frame, std::memory_order_relaxed);
			return &found->second;
		};
		character.Bound = find(*character.Clip);
		character.FadeBound = *character.FadeFrom ? find(*character.FadeFrom) : nullptr;
		return character.Bound && (character.FadeBound || !*character.FadeFrom);
	}

	void PoseStore::Describe(const ECS::Registry& registry, float lag, const DrawnView& view, Character& character) noexcept
	{
		const auto& animator = *character.Animator;
		auto& request = character.Request;
		// The bindings keep the skeleton for whoever draws it after the scene let go of it.
		request.Skeleton = &character.Bound->Skeleton;
		character.Hero = animator.Hero;
		// The frame shows the pose `lag` before the last step's.
		if (*character.Clip && character.Bound->Result)
		{
			request.Clip = character.Clip->get();
			request.Binding = &*character.Bound->Result;
			request.Time = AdvanceClipTime(animator.Time, -lag * animator.Speed, request.Clip->Compressed.Duration(),
				animator.Loop);
		}
		if (character.FadeBound && character.FadeBound->Result && animator.FadeLength > 0.0f)
		{
			request.FadeFrom = character.FadeFrom->get();
			request.FadeBinding = &*character.FadeBound->Result;
			request.FadeTime = AdvanceClipTime(animator.FadeFromTime, -lag * animator.Speed,
				request.FadeFrom->Compressed.Duration(), animator.Loop);
			request.Weight = std::clamp((animator.FadeElapsed - lag) / animator.FadeLength, 0.0f, 1.0f);
		}
		if (const auto* placed = registry.TryGet<ECS::WorldTransformComponent>(request.Entity))
			Measure(placed->World, character.Bound->Size, view, character.Pixels, character.LodError);
	}

	void PoseStore::ChooseHeroes(const PoseTiers& tiers)
	{
		std::size_t marked = 0;
		m_Tall.clear();
		for (const auto& character : m_Characters)
			if (character.Hero)
				++marked;
			else if (character.Pixels >= tiers.HeroPixels)
				m_Tall.push_back(character.Pixels);
		float line = tiers.HeroPixels;
		const auto room = tiers.MaxHeroes > marked ? tiers.MaxHeroes - marked : 0;
		if (line > 0.0f && m_Tall.size() > room)
		{
			const auto last = m_Tall.begin() + static_cast<std::ptrdiff_t>(room);
			std::nth_element(m_Tall.begin(), last, m_Tall.end(), std::greater<>());
			// Whoever ties with the first one left out stays out too.
			line = std::nextafter(*last, std::numeric_limits<float>::max());
		}
		for (auto& character : m_Characters)
			character.Hero = character.Hero || line <= 0.0f || character.Pixels >= line;
	}

	void PoseStore::Update(const Scene& scene, ECS::Registry& registry, JobSystem* workers, float lag, const PoseTiers& tiers,
		const DrawnView& view)
	{
		++m_Frame;
		m_Characters.clear();
		registry.View<const ECS::AnimatorComponent>().Each([&](ECS::Entity entity, const ECS::AnimatorComponent& animator)
		{
			auto& character = m_Characters.emplace_back();
			character.Animator = &animator;
			character.Request.Entity = entity;
			return true;
		});
		const auto count = static_cast<std::uint32_t>(m_Characters.size());
		const auto runs = std::min(count, workers ? (workers->GetWorkerCount() + 1) * RunsPerThread : 1u);
		std::atomic<bool> unbound = false;
		const auto look = [&](std::uint32_t run) noexcept
		{
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * run / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (run + 1) / runs);
			for (auto& character : std::span(m_Characters).subspan(first, last - first))
				if (!Look(scene, character))
					unbound.store(true, std::memory_order_relaxed);
				else if (character.Bound)
					Describe(registry, lag, view, character);
		};
		if (workers)
			workers->ParallelFor(runs, look);
		else if (runs != 0)
			look(0);
		// Pairs met for the first time.
		if (unbound.load(std::memory_order_relaxed))
			for (auto& character : m_Characters)
			{
				if (!character.Request.Skeleton || (character.Bound && (character.FadeBound || !*character.FadeFrom)))
					continue;
				const auto& skeleton = *character.Request.Skeleton;
				character.Bound = &Find(skeleton, *character.Clip);
				if (*character.FadeFrom)
					character.FadeBound = &Find(skeleton, *character.FadeFrom);
				Describe(registry, lag, view, character);
			}
		std::erase_if(m_Characters, [](const Character& character) { return !character.Request.Skeleton; });
		std::erase_if(m_Bindings, [this](const auto& entry) { return m_Frame - entry.second.LastUsed > KeptFrames; });

		ChooseHeroes(tiers);
		std::size_t joints = 0;
		for (const auto& character : m_Characters)
			joints += character.Hero ? (*character.Request.Skeleton)->Joints.size() : 0;
		m_Joints.resize(joints);
		m_Posed.clear();
		m_Jobs.clear();
		m_NewShared.clear();
		m_NewJoints.clear();
		joints = 0;
		for (const auto& character : m_Characters)
		{
			const auto& request = character.Request;
			auto& posed = m_Posed.emplace_back(request.Entity, request.Skeleton);
			posed.LodError = character.LodError;
			if (character.Hero)
			{
				const auto own = std::span(m_Joints).subspan(joints, (*request.Skeleton)->Joints.size());
				joints += own.size();
				m_Jobs.push_back({ &request, own });
				posed.Joints = own;
			}
			else
			{
				posed.Shared = &Share(character, tiers);
				posed.Joints = posed.Shared->Joints;
			}
		}
		for (std::size_t index = 0; index < m_NewShared.size(); ++index)
			m_Jobs.push_back({ &m_NewShared[index], m_NewJoints[index] });
		Sample(workers);
	}

	void PoseStore::Pose(std::span<const PoseRequest> requests, JobSystem* workers)
	{
		std::size_t joints = 0;
		for (const auto& request : requests)
			joints += (*request.Skeleton)->Joints.size();
		m_Joints.resize(joints);
		m_Posed.clear();
		m_Jobs.clear();
		joints = 0;
		for (const auto& request : requests)
		{
			const auto own = std::span(m_Joints).subspan(joints, (*request.Skeleton)->Joints.size());
			joints += own.size();
			m_Jobs.push_back({ &request, own });
			m_Posed.push_back({ request.Entity, request.Skeleton, own });
		}
		Sample(workers);
	}

	void PoseStore::Sample(JobSystem* workers)
	{
		const auto count = static_cast<std::uint32_t>(m_Jobs.size());
		const auto runs = std::min(count, workers ? (workers->GetWorkerCount() + 1) * RunsPerThread : 1u);
		// It grows here, so the workers never allocate.
		if (m_Scratch.size() < runs * PosesPerRun)
			m_Scratch.resize(runs * PosesPerRun);
		const auto pose = [&](std::uint32_t run) noexcept
		{
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * run / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (run + 1) / runs);
			const auto scratch = std::span(m_Scratch).subspan(run * PosesPerRun, PosesPerRun);
			for (auto index = first; index < last; ++index)
				PoseCharacter(*m_Jobs[index].Request, scratch, m_Jobs[index].Joints);
		};
		if (workers)
			workers->ParallelFor(runs, pose);
		else
			for (std::uint32_t run = 0; run < runs; ++run)
				pose(run);
	}
}
