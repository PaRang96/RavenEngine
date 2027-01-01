#include "Animation/Animators.hpp"

#include "Animation/JointView.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Math/SimulationMath.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <set>
#include <tuple>

namespace Raven
{
	namespace
	{
		// Characters go to the workers in runs, a few per thread, so that neither one queued job a character nor one
		// slow run decides the frame's wait.
		constexpr std::uint32_t RunsPerThread = 4;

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

	const std::shared_ptr<const AnimationClip>& FindClip(const Scene& scene, AssetId id) noexcept
	{
		static const std::shared_ptr<const AnimationClip> none;
		const auto* lease = id.IsValid() ? scene.FindAsset(id) : nullptr;
		return lease ? lease->GetAnimation() : none;
	}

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
		if (request.Graph)
		{
			SampleGraph(*request.Graph, *request.GraphOn, skeleton, *request.States, request.Speed, request.Lag,
				scratch.subspan(MaxSkeletonJoints), poses);
			return JointModelMatrices(skeleton, poses, joints);
		}
		const auto sampled = scratch.subspan(MaxSkeletonJoints, MaxSkeletonJoints);
		rest(poses);
		const auto play = [&](const AnimationClip& clip, const ClipBinding& binding, float time, std::span<JointPose> into)
		{
			SampleBound(clip, binding, time, sampled, into);
			if (request.InPlace)
				HoldInPlace(clip, binding, time, into);
		};
		if (request.Binding)
			play(*request.Clip, *request.Binding, request.Time, poses);
		if (!request.FadeBinding || request.Weight >= 1.0f)
			return JointModelMatrices(skeleton, poses, joints);
		const auto from = scratch.subspan(2 * MaxSkeletonJoints, count);
		rest(from);
		play(*request.FadeFrom, *request.FadeBinding, request.FadeTime, from);
		BlendPoses(from, poses, request.Weight);
		JointModelMatrices(skeleton, from, joints);
	}

	void SetTimes(PoseRequest& request, const ECS::AnimatorComponent& animator, float lag) noexcept
	{
		if (request.Clip)
		{
			request.InPlace = animator.InPlace;
			request.Time = AdvanceClipTime(animator.Time, -lag * animator.Speed, request.Clip->Compressed.Duration(),
				animator.Loop);
		}
		if (!request.FadeFrom)
			return;
		request.FadeTime = AdvanceClipTime(animator.FadeFromTime, -lag * animator.Speed,
			request.FadeFrom->Compressed.Duration(), animator.Loop);
		request.Weight = std::clamp((animator.FadeElapsed - lag) / animator.FadeLength, 0.0f, 1.0f);
	}

	namespace
	{
		// The graphs one step's characters play, resolved once for each.
		class SceneGraphs
		{
		public:
			SceneGraphs(Scene& scene, const AssetCatalog* catalog) : m_Scene(scene), m_Catalog(catalog) {}

			// Null before the graph is loaded. Borrowed until the next call for a graph not asked for before.
			std::size_t Find(AssetId id)
			{
				for (std::size_t index = m_Graphs.size(); index-- > 0;)
					if (m_Graphs[index].Id == id)
						return index;
				auto& entry = m_Graphs.emplace_back(id);
				if (const auto* lease = Use(id, AssetKind::AnimationGraph); lease && lease->GetAnimationGraph())
				{
					entry.Graph.Graph = lease->GetAnimationGraph().get();
					entry.Revision = lease->GetRevision();
					for (const auto& clip : entry.Graph.Graph->Clips)
					{
						const auto* held = Use(clip, AssetKind::Animation);
						entry.Graph.Clips.push_back(held ? held->GetAnimation().get() : nullptr);
					}
				}
				return m_Graphs.size() - 1;
			}

			const GraphClips& Get(std::size_t index) const { return m_Graphs[index].Graph; }

			// Warns once for each version of a graph about events that never happen, once its clips are known.
			void ReportLateEvents() const
			{
				static std::set<std::pair<AssetId, std::uint64_t>> checked;
				for (const auto& entry : m_Graphs)
				{
					if (!entry.Graph.Graph || entry.Graph.Graph->MostEvents == 0 || checked.contains({ entry.Id, entry.Revision }) ||
						std::ranges::find(entry.Graph.Clips, nullptr) != entry.Graph.Clips.end())
						continue;
					checked.emplace(entry.Id, entry.Revision);
					for (const auto& layer : entry.Graph.Graph->Layers)
						for (const auto& state : layer.States)
							for (const auto& clip : state.Blend)
								for (const auto& event : clip.Events)
									if (const float length = entry.Graph.Clips[clip.Clip]->Compressed.Duration(); event.Seconds > length)
										Log(LogLevel::Warning, std::format("Animation graph {}: event \"{}\" of state \"{}\" is at {:.2f} "
											"seconds, but its clip ends at {:.2f}, so it never happens", entry.Id.ToString(), event.Text,
											state.Text, event.Seconds, length));
				}
			}

			// Warns once for each version of a graph.
			void ReportDropped(std::size_t index) const
			{
				static std::set<std::pair<AssetId, std::uint64_t>> reported;
				const auto& entry = m_Graphs[index];
				if (!reported.emplace(entry.Id, entry.Revision).second)
					return;
				std::string names;
				for (const auto& parameter : entry.Graph.Graph->Parameters)
					names += (names.empty() ? "" : ", ") + parameter.Text;
				Log(LogLevel::Warning, std::format("Animation graph {}: the game sets a parameter it does not have, which is "
					"dropped; it has {}", entry.Id.ToString(), names.empty() ? "none" : names));
			}

		private:
			const AssetLease* Use(AssetId id, AssetKind kind)
			{
				if (!id.IsValid())
					return nullptr;
				const auto* held = m_Scene.FindAsset(id);
				return held || !m_Catalog ? held : m_Scene.TryUseAsset(*m_Catalog, id, kind);
			}

			struct Entry
			{
				AssetId Id;
				GraphClips Graph;
				std::uint64_t Revision = 0;
			};
			Scene& m_Scene;
			const AssetCatalog* m_Catalog;
			std::vector<Entry> m_Graphs;
		};

		// Entities marked by index, so a walk over thousands tests each without finding a pool (docs/CodingRules.md, rule 8).
		class EntityMarks
		{
		public:
			void Add(ECS::Entity entity)
			{
				const auto index = ECS::Detail::EntityAccess::Index(entity);
				if (index >= m_Marks.size())
					m_Marks.resize(index + 1, 0);
				m_Marks[index] = 1;
				m_Marked.push_back(index);
			}
			bool Has(ECS::Entity entity) const noexcept
			{
				const auto index = ECS::Detail::EntityAccess::Index(entity);
				return index < m_Marks.size() && m_Marks[index];
			}
			void Clear() noexcept
			{
				for (const auto index : m_Marked)
					m_Marks[index] = 0;
				m_Marked.clear();
			}

		private:
			std::vector<std::uint8_t> m_Marks;
			std::vector<std::uint32_t> m_Marked;
		};

		// A character that plays a graph, on one step.
		struct PlayingGraph
		{
			ECS::AnimationGraphComponent* States = nullptr;
			ECS::AnimatorComponent* Animator = nullptr;
			std::size_t Graph = 0;
			ECS::Entity Entity;
		};

		// An event one of them sent: its index among them, and the event's name.
		struct SentEvent
		{
			std::uint32_t Character = 0;
			std::uint64_t Name = 0;
		};

		// The scene's characters that play a loaded graph into `playing`, each scene-owned one marked in `graphed`. Returns
		// the most events one of them can send in a step.
		std::size_t FindPlaying(Scene& scene, ECS::Registry& registry, SceneGraphs& graphs, EntityMarks& graphed,
			std::vector<PlayingGraph>& playing)
		{
			playing.clear();
			std::size_t mostEvents = 0;
			registry.View<ECS::AnimationGraphComponent, ECS::AnimatorComponent>().Each(
				[&](ECS::Entity entity, ECS::AnimationGraphComponent& states, ECS::AnimatorComponent& animator)
			{
				if (!scene.Owns(entity))
					return;
				graphed.Add(entity);
				const auto index = graphs.Find(states.Graph.Id);
				const auto* graph = graphs.Get(index).Graph;
				if (!graph)
					return;
				mostEvents = std::max<std::size_t>(mostEvents, graph->MostEvents);
				playing.push_back({ &states, &animator, index, entity });
			});
			graphs.ReportLateEvents();
			return mostEvents;
		}

		// Moves a mover by its graph's clips for the next step, as much as they decide. Only a few move by their clips at any
		// time, so only they are looked up. A worker marks nothing but its own characters' components as changed.
		void MoveByClips(ECS::Registry& registry, ECS::Entity entity, const GraphStep& result) noexcept
		{
			const auto* place = registry.TryGet<const ECS::TransformComponent>(entity);
			if (auto* mover = place ? registry.TryGet<ECS::MoverComponent>(entity) : nullptr)
			{
				// A mover stands upright, so its heading alone turns it.
				const float sin = SimulationMath::Sin(place->Rotation.Z), cos = SimulationMath::Cos(place->Rotation.Z);
				const float x = result.Velocity.X * place->Scale.X, y = result.Velocity.Y * place->Scale.Y;
				mover->ClipVelocity = { x * cos - y * sin, x * sin + y * cos, 0.0f };
				mover->ClipShare = result.Share;
			}
		}

		// Hands the events the pieces sent to the game: piece by piece, `room` apart, `counts` of them each.
		void SendEvents(Scene& scene, std::span<const PlayingGraph> all, std::span<const SentEvent> sent,
			std::span<const std::uint32_t> counts, std::size_t room, AnimationEvents& events)
		{
			const auto access = scene.GetAccess();
			for (std::size_t chunk = 0; chunk < counts.size(); ++chunk)
				for (const auto& each : sent.subspan(chunk * room, counts[chunk]))
					events.Events.push_back({ access.GetRef(all[each.Character].Entity), AnimationName(each.Name) });
			// The registry's order differs between runs. One character's events are already in theirs.
			std::ranges::stable_sort(events.Events, {}, [](const AnimationEvent& event) { return event.Entity.Id; });
		}

		// A step's characters that play a graph, each marked in `graphed`. Returns how many there are.
		std::size_t StepGraphs(Scene& scene, ECS::Registry& registry, float seconds, JobSystem* workers, const AssetCatalog* catalog,
			AnimationEvents* events, EntityMarks& graphed)
		{
			// Characters one worker takes at a time.
			constexpr std::size_t Chunk = 128;
			// Kept for their memory alone.
			thread_local std::vector<PlayingGraph> playing;
			thread_local std::vector<SentEvent> sent;
			thread_local std::vector<std::uint32_t> sentCounts;
			SceneGraphs graphs(scene, catalog);
			const auto mostEvents = FindPlaying(scene, registry, graphs, graphed, playing);
			constexpr std::size_t None = ~std::size_t{ 0 };
			std::atomic<std::size_t> dropped = None;
			const std::span<const PlayingGraph> all = playing;
			const auto chunks = static_cast<std::uint32_t>((all.size() + Chunk - 1) / Chunk);
			// Each piece has room for every event it could send, so the workers never allocate.
			const auto room = Chunk * mostEvents;
			if (sent.size() < chunks * room)
				sent.resize(chunks * room);
			sentCounts.assign(chunks, 0);
			// The workers' own thread_local vectors are other ones.
			const std::span<SentEvent> toSend = sent;
			const std::span<std::uint32_t> counts = sentCounts;
			const auto step = [&](std::uint32_t chunk) noexcept
			{
				const auto first = chunk * Chunk;
				const auto last = std::min(first + Chunk, all.size());
				auto next = chunk * room;
				for (auto index = first; index < last; ++index)
				{
					const auto& each = all[index];
					const auto result = StepGraph(graphs.Get(each.Graph), *each.States, *each.Animator, seconds);
					if (result.Names == GraphNames::Dropped)
						dropped.store(each.Graph, std::memory_order_relaxed);
					for (const auto name : std::span(result.Events).first(result.EventCount))
						toSend[next++] = { static_cast<std::uint32_t>(index), name };
					if (result.Share > 0.0f)
						MoveByClips(registry, each.Entity, result);
				}
				counts[chunk] = static_cast<std::uint32_t>(next - chunk * room);
			};
			if (workers)
				workers->ParallelFor(chunks, step);
			else
				for (std::uint32_t chunk = 0; chunk < chunks; ++chunk)
					step(chunk);
			if (const auto graph = dropped.load(std::memory_order_relaxed); graph != None)
				graphs.ReportDropped(graph);
			if (events)
				SendEvents(scene, all, toSend, counts, room, *events);
			return all.size();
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

	void StepAnimators(Scene& scene, ECS::Registry& registry, float seconds, JobSystem* workers, const AssetCatalog* catalog,
		AnimationEvents* events)
	{
		if (events)
			events->Events.clear();
		const bool graphs = registry.Count<ECS::AnimationGraphComponent>() != 0;
		// Kept for its memory alone.
		thread_local EntityMarks graphed;
		graphed.Clear();
		// Without another animator the walk over them all is spared.
		if (graphs && StepGraphs(scene, registry, seconds, workers, catalog, events, graphed) ==
			registry.Count<ECS::AnimatorComponent>())
			return;
		// Animators one worker takes at a time.
		constexpr std::uint32_t Chunk = 512;
		// Kept for its memory alone; the pointers are good until this step's end.
		thread_local std::vector<ECS::AnimatorComponent*> animators;
		animators.clear();
		// A graph's characters were stepped above.
		registry.View<ECS::AnimatorComponent>().Each([&](ECS::Entity entity, ECS::AnimatorComponent& animator)
		{
			if (scene.Owns(entity) && !graphed.Has(entity))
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

	const PoseStore::BoundGraph* PoseStore::FindGraph(const Scene& scene, const std::shared_ptr<const ModelSkeleton>& skeleton,
		AssetId graph)
	{
		const auto* lease = graph.IsValid() ? scene.FindAsset(graph) : nullptr;
		if (!lease || !lease->GetAnimationGraph())
			return nullptr;
		const auto& source = lease->GetAnimationGraph();
		const auto [entry, added] = m_Graphs.try_emplace({ skeleton.get(), source.get() });
		auto& bound = entry->second;
		if (added)
		{
			bound.Source = source;
			bound.Skeleton = skeleton;
			bound.Clips.Graph = source.get();
			std::vector<std::string> missing;
			bound.On.Masks = BindMasks(*source, *skeleton, missing);
			for (const auto& joint : missing)
				Log(LogLevel::Warning, std::format("Animation graph {}: a mask names joint \"{}\", which the skeleton does not "
					"have", graph.ToString(), joint));
		}
		// A clip may arrive or reload at any time, so what they are is read again once a frame.
		if (bound.LastUsed != m_Frame)
		{
			bound.LastUsed = m_Frame;
			bound.Clips.Clips.clear();
			bound.On.Clips.clear();
			for (const auto& id : source->Clips)
			{
				const auto& clip = FindClip(scene, id);
				bound.Clips.Clips.push_back(clip.get());
				bound.On.Clips.push_back(Bind(skeleton, clip));
			}
		}
		return &bound;
	}

	const SharedPose& PoseStore::Share(const Character& character)
	{
		auto& binding = *character.Bound;
		const auto frame = character.SharedFrame;
		// A clip that stays in place anyway has one list for both.
		auto& shared = binding.Shared[character.Request.InPlace && !binding.Clip->Path.Samples.empty()];
		if (frame >= shared.size())
			shared.resize(frame + 1);
		auto& pose = shared[frame];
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

	bool PoseStore::Look(const Scene& scene, Character& character, LastPlayed& last) noexcept
	{
		const auto& animator = *character.Animator;
		auto& request = character.Request;
		if (!scene.Owns(request.Entity))
			return true;
		if (!last.FoundSkeleton || !(last.Skeleton == animator.Skeleton.Id))
		{
			const auto* lease = scene.FindAsset(animator.Skeleton.Id);
			if (!lease || !lease->GetSkeleton())
				return true;
			last = { animator.Skeleton.Id, {}, &lease->GetSkeleton() };
		}
		request.Skeleton = last.FoundSkeleton;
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
		if (!last.Bound || !(last.Clip == animator.Clip.Id))
		{
			last.Clip = animator.Clip.Id;
			last.FoundClip = &FindClip(scene, last.Clip);
			last.Bound = find(*last.FoundClip);
		}
		character.Clip = last.FoundClip;
		character.Bound = last.Bound;
		character.FadeBound = *character.FadeFrom ? find(*character.FadeFrom) : nullptr;
		return character.Bound && (character.FadeBound || !*character.FadeFrom);
	}

	void PoseStore::Describe(const ECS::Registry& registry, float lag, const PoseTiers& tiers, const DrawnView& view,
		Character& character) noexcept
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
		}
		if (character.FadeBound && character.FadeBound->Result && animator.FadeLength > 0.0f)
		{
			request.FadeFrom = character.FadeFrom->get();
			request.FadeBinding = &*character.FadeBound->Result;
		}
		SetTimes(request, animator, lag);
		if (const auto* placed = registry.TryGet<ECS::WorldTransformComponent>(request.Entity))
			Measure(placed->World, character.Bound->Size, view, character.Pixels, character.LodError);
		if (request.Binding)
		{
			// A step's rounding must not hold a pose back by one.
			const auto frame = static_cast<std::uint32_t>(request.Time * SharedRate + 1.0e-3f);
			const auto hold = std::max(tiers.Hold, character.Pixels < tiers.FarPixels ? 4u :
				character.Pixels < tiers.SmallPixels ? 2u : 1u);
			character.SharedFrame = frame & ~(hold - 1);
		}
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
		m_Animators.clear();
		registry.View<const ECS::AnimatorComponent>().Each([&](ECS::Entity entity, const ECS::AnimatorComponent& animator)
		{
			m_Animators.emplace_back(entity, &animator);
		});
		m_Characters.resize(m_Animators.size());
		const auto count = static_cast<std::uint32_t>(m_Characters.size());
		const auto runs = std::min(count, workers ? (workers->GetWorkerCount() + 1) * RunsPerThread : 1u);
		std::atomic<bool> unbound = false;
		const auto look = [&](std::uint32_t run) noexcept
		{
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * run / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (run + 1) / runs);
			LastPlayed played;
			for (auto index = first; index < last; ++index)
			{
				auto& character = m_Characters[index];
				character = {};
				std::tie(character.Request.Entity, character.Animator) = m_Animators[index];
				if (!Look(scene, character, played))
					unbound.store(true, std::memory_order_relaxed);
				else if (character.Bound)
					Describe(registry, lag, tiers, view, character);
			}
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
				Describe(registry, lag, tiers, view, character);
			}
		std::erase_if(m_Characters, [](const Character& character) { return !character.Request.Skeleton; });
		std::erase_if(m_Bindings, [this](const auto& entry) { return m_Frame - entry.second.LastUsed > KeptFrames; });
		std::erase_if(m_Graphs, [this](const auto& entry) { return m_Frame - entry.second.LastUsed > KeptFrames; });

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
		const bool graphs = registry.Count<ECS::AnimationGraphComponent>() != 0;
		for (auto& character : m_Characters)
		{
			auto& request = character.Request;
			auto& posed = m_Posed.emplace_back(request.Entity, request.Skeleton);
			posed.LodError = character.LodError;
			if (character.Hero)
			{
				const auto own = std::span(m_Joints).subspan(joints, (*request.Skeleton)->Joints.size());
				joints += own.size();
				// A crowd shows the clip the graph's step gave the animator.
				if (const auto* states = graphs ? registry.TryGet<const ECS::AnimationGraphComponent>(request.Entity) : nullptr)
					if (const auto* bound = FindGraph(scene, *request.Skeleton, states->Graph.Id))
					{
						request.Graph = &bound->Clips;
						request.GraphOn = &bound->On;
						request.States = states;
						request.Speed = character.Animator->Speed;
						request.Lag = lag;
					}
				m_Jobs.push_back({ &request, own });
				posed.Joints = own;
			}
			else
			{
				posed.Shared = &Share(character);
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
		if (m_Scratch.size() < runs * CharacterScratchPoses)
			m_Scratch.resize(runs * CharacterScratchPoses);
		const auto pose = [&](std::uint32_t run) noexcept
		{
			const auto first = static_cast<std::uint32_t>(std::uint64_t{ count } * run / runs);
			const auto last = static_cast<std::uint32_t>(std::uint64_t{ count } * (run + 1) / runs);
			const auto scratch = std::span(m_Scratch).subspan(run * CharacterScratchPoses, CharacterScratchPoses);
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
