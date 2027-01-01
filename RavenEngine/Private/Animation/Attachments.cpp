#include "Animation/Attachments.hpp"

#include "Animation/AnimationClip.hpp"
#include "Animation/JointView.hpp"
#include "Assets/ModelFile.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <utility>

namespace Raven
{
	namespace
	{
		// Steps a rig, clip or graph nobody plays is kept, so one that comes and goes is bound once.
		constexpr std::uint64_t KeptSteps = 600;
		// Characters one worker poses at a time: pieces large enough that waking a worker costs less than the piece.
		constexpr std::size_t Chunk = 64;
		// Characters that play a graph one worker poses at a time: a graph blends its states' clips over every joint of the
		// chain, where one clip plays only the held joints' kept places.
		constexpr std::size_t GraphChunk = 4;

		constexpr auto NoDense = ECS::Detail::PoolView::NoIndex;

		// Where the entity's value sits in the pool, or NoDense; the pool's own lookup goes by index alone.
		std::uint32_t FindDense(const ECS::Detail::PoolView& pool, ECS::Entity entity) noexcept
		{
			const auto dense = pool.Find(entity);
			return dense != NoDense && pool.Entities[dense] == entity ? dense : NoDense;
		}

		template<typename T>
		const T* Find(const ECS::Detail::PoolView& pool, ECS::Entity entity) noexcept
		{
			const auto dense = FindDense(pool, entity);
			return dense == NoDense ? nullptr : &pool.At<const T>(dense);
		}

		bool Same(const Mat4& left, const Mat4& right) noexcept
		{
			return std::memcmp(&left, &right, sizeof(left)) == 0;
		}

		// Held joints are kept this many times as often as a clip samples its joints: a fast swing moves the hand along an
		// arc, and interpolating the hand's place cuts across it, by up to 3.7 cm between the Knight's samples, and by
		// 0.5 mm at four times the rate (docs/CrowdsDesign.md, section 14).
		constexpr float HeldSampleRate = ClipSampleRate * 4.0f;

		// The scale, rotation and position that make `model`; false when it has a shear or a collapsed axis.
		bool Decompose(const Mat4& model, JointPose& pose) noexcept
		{
			Vec3 axes[3];
			float scale[3];
			for (std::size_t column = 0; column < 3; ++column)
			{
				axes[column] = { model(0, column), model(1, column), model(2, column) };
				scale[column] = std::sqrt(Dot(axes[column], axes[column]));
				if (!(scale[column] > 1.0e-6f) || !std::isfinite(scale[column]))
					return false;
				axes[column] = axes[column] * (1.0f / scale[column]);
			}
			// A mirrored joint: its first axis is scaled by a negative number.
			if (Dot(Cross(axes[0], axes[1]), axes[2]) < 0.0f)
			{
				scale[0] = -scale[0];
				axes[0] = axes[0] * -1.0f;
			}
			pose.Rotation = QuatFromBasis(axes[0], axes[1], axes[2]);
			pose.Scale = { scale[0], scale[1], scale[2] };
			pose.Position = { model(0, 3), model(1, 3), model(2, 3) };
			const auto back = JointPoseMatrix(pose);
			for (std::size_t row = 0; row < 3; ++row)
				for (std::size_t column = 0; column < 4; ++column)
					if (!(std::abs(back(row, column) - model(row, column)) <= 1.0e-4f))
						return false;
			return true;
		}

		// Entities one worker places at a time.
		constexpr std::size_t Piece = 1024;

		// Runs `each(piece, begin, end)` over [0, count) in pieces of `size`, on the workers when there are several.
		template<typename Each>
		void InPieces(JobSystem* workers, std::size_t count, std::size_t size, const Each& each)
		{
			const auto pieces = static_cast<std::uint32_t>((count + size - 1) / size);
			const auto run = [&](std::uint32_t piece) noexcept { each(piece, piece * size, std::min((piece + 1) * size, count)); };
			if (workers && pieces > 1)
				workers->ParallelFor(pieces, run);
			else
				for (std::uint32_t piece = 0; piece < pieces; ++piece)
					run(piece);
		}


		std::uint64_t NameOf(const ECS::JointAttachmentComponent& attachment) noexcept
		{
			return ECS::Detail::StableHash(GetJoint(attachment));
		}
	}

	JointChain MakeJointChain(const ModelSkeleton& skeleton, std::span<const std::uint32_t> joints)
	{
		std::vector<bool> wanted(skeleton.Joints.size());
		for (auto joint : joints)
			for (auto at = static_cast<std::int32_t>(joint); at >= 0; at = skeleton.Joints[static_cast<std::size_t>(at)].Parent)
				wanted[static_cast<std::size_t>(at)] = true;
		ModelSkeleton chain;
		JointChain result;
		result.Places.assign(skeleton.Joints.size(), ClipBinding::NoTarget);
		// Parents come first, so theirs are known.
		for (std::size_t joint = 0; joint < skeleton.Joints.size(); ++joint)
		{
			if (!wanted[joint])
				continue;
			result.Places[joint] = static_cast<std::uint16_t>(chain.Joints.size());
			auto& own = chain.Joints.emplace_back(skeleton.Joints[joint]);
			if (own.Parent >= 0)
				own.Parent = result.Places[static_cast<std::size_t>(own.Parent)];
		}
		result.Skeleton = std::make_shared<const ModelSkeleton>(std::move(chain));
		return result;
	}

	ClipBinding BindToChain(const ClipBinding& whole, const JointChain& chain)
	{
		ClipBinding result;
		result.Targets.reserve(whole.Targets.size());
		result.Wanted.reserve(whole.Targets.size());
		for (const auto target : whole.Targets)
		{
			const auto place = target == ClipBinding::NoTarget ? ClipBinding::NoTarget : chain.Places[target];
			result.Targets.push_back(place);
			result.Wanted.push_back(place != ClipBinding::NoTarget);
		}
		return result;
	}

	void Attachments::ReportUnanimated(const Scene& scene, ECS::Entity entity)
	{
		if (const auto id = scene.GetRef(entity); m_Reported.insert(id.Id).second)
			Log(LogLevel::Warning, std::format("\"{}\" (entity {:016x}) is attached to a joint, but its parent is no animated "
				"character: it has no AnimatorComponent. The entity stays where its transform says", scene.GetLabel(entity), id.Id));
	}

	Attachments::Rig& Attachments::FindRig(const std::shared_ptr<const ModelSkeleton>& skeleton)
	{
		const auto found = std::ranges::find(m_Rigs, skeleton, [](const auto& rig) { return rig->Whole; });
		auto& rig = found == m_Rigs.end() ? *m_Rigs.emplace_back(std::make_unique<Rig>(skeleton)) : **found;
		rig.LastUsed = m_Step;
		return rig;
	}

	std::uint32_t Attachments::FindJoint(Rig& rig, const ECS::JointAttachmentComponent& attachment)
	{
		for (const auto& known : rig.Names)
			if (known.Name == attachment.Joint)
				return known.Joint;
		const auto name = GetJoint(attachment);
		const auto& joints = rig.Whole->Joints;
		const auto found = std::ranges::find_if(joints, [&](const ModelJoint& joint) { return IsNamed(joint, name); });
		auto& added = rig.Names.emplace_back(attachment.Joint);
		if (found == joints.end())
		{
			Log(LogLevel::Warning, std::format("An entity is attached to joint \"{}\", which the character's skeleton does not "
				"have; it stays where its transform says", name));
			return NoJoint;
		}
		added.Joint = static_cast<std::uint32_t>(found - joints.begin());
		rig.Grown = true;
		return added.Joint;
	}

	const Attachments::BoundClip* Attachments::Bind(Rig& rig, const std::shared_ptr<const AnimationClip>& clip)
	{
		if (!clip)
			return nullptr;
		auto bound = std::ranges::find(rig.Clips, clip, &BoundClip::Clip);
		if (bound == rig.Clips.end())
		{
			bound = rig.Clips.emplace(rig.Clips.end(), clip);
			// The pose store reports a refusal.
			if (const auto whole = BindClip(*rig.Whole, *clip))
			{
				bound->On = BindToChain(*whole, rig.Chain);
				Keep(rig, *bound);
			}
		}
		bound->LastUsed = m_Step;
		return bound->On ? &*bound : nullptr;
	}

	const Attachments::BoundGraph* Attachments::FindGraph(const Scene& scene, Rig& rig, AssetId graph)
	{
		const auto* lease = graph.IsValid() ? scene.FindAsset(graph) : nullptr;
		if (!lease || !lease->GetAnimationGraph())
			return nullptr;
		const auto& source = lease->GetAnimationGraph();
		auto bound = std::ranges::find(rig.Graphs, source, &BoundGraph::Source);
		if (bound == rig.Graphs.end())
		{
			bound = rig.Graphs.emplace(rig.Graphs.end(), source);
			bound->Clips.Graph = source.get();
			// Masks of joints beside the chain are no mistake here.
			std::vector<std::string> beside;
			bound->On.Masks = BindMasks(*source, *rig.Chain.Skeleton, beside);
		}
		// A clip may arrive or reload at any time, so what they are is read again on every step.
		if (bound->LastUsed != m_Step)
		{
			bound->LastUsed = m_Step;
			bound->Clips.Clips.clear();
			bound->On.Clips.clear();
			bound->On.Kept.clear();
			for (const auto& id : source->Clips)
			{
				const auto& clip = FindClip(scene, id);
				bound->Clips.Clips.push_back(clip.get());
				const auto* clipBound = Bind(rig, clip);
				bound->On.Clips.push_back(clipBound ? &*clipBound->On : nullptr);
				// The step reads only the chain's joints, whose samples Keep decoded once.
				bound->On.Kept.push_back(clipBound ? KeptSamples{ clipBound->Tracks, clipBound->Frames } : KeptSamples{});
			}
		}
		return &*bound;
	}

	const Attachments::StepClip& Attachments::FindStepClip(const Scene& scene, Rig& rig, AssetId id)
	{
		for (const auto& known : m_StepClips)
			if (known.On == &rig && known.Id == id)
				return known;
		const auto& clip = FindClip(scene, id);
		return m_StepClips.emplace_back(&rig, id, clip.get(), Bind(rig, clip));
	}

	Attachments::Pools Attachments::GetPools(ECS::Registry& registry)
	{
		return { registry.GetPool(ECS::ComponentTraits<ECS::JointAttachmentComponent>::Info),
			registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info),
			registry.GetPool(ECS::ComponentTraits<ECS::AnimatorComponent>::Info) };
	}

	std::uint32_t Attachments::IndexOf(ECS::Entity entity) const noexcept
	{
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		const auto at = index < m_AttachedOf.size() ? m_AttachedOf[index] : NoSlot;
		return at != NoSlot && m_Attached[at].Entity == entity ? at : NoSlot;
	}

	std::uint32_t Attachments::Hold(const Scene& scene, const Pools& pools, ECS::Entity character, std::uint32_t animator)
	{
		const auto index = ECS::Detail::EntityAccess::Index(character);
		if (index >= m_SlotOf.size())
			m_SlotOf.resize(index + 1, NoSlot);
		if (const auto slot = m_SlotOf[index]; slot != NoSlot)
			return slot;
		const auto& component = pools.Animators.At<const ECS::AnimatorComponent>(animator);
		auto* rig = FindRig(scene, component.Skeleton.Id);
		if (!rig)
			return NoSlot;
		const Character made{ character, scene.GetRef(character), component.Skeleton.Id, &component, animator, rig };
		std::uint32_t slot;
		if (m_FreeSlots.empty())
		{
			slot = static_cast<std::uint32_t>(m_Characters.size());
			m_Characters.push_back(made);
		}
		else
		{
			slot = m_FreeSlots.back();
			m_FreeSlots.pop_back();
			m_Characters[slot] = made;
		}
		return m_SlotOf[index] = slot;
	}

	void Attachments::Add(const Scene& scene, const Pools& pools, ECS::Entity entity)
	{
		const auto& attachment = *Find<ECS::JointAttachmentComponent>(pools.Attachments, entity);
		const auto parent = scene.GetParent(entity);
		const auto at = static_cast<std::uint32_t>(m_Attached.size());
		Attached attached{ entity, parent, attachment.Joint, NameOf(attachment) };
		attached.Asks = attachment.PlaceOnStep;
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		if (index >= m_AttachedOf.size())
			m_AttachedOf.resize(index + 1, NoSlot);
		m_AttachedOf[index] = at;
		const auto animator = parent.IsNull() ? NoDense : FindDense(pools.Animators, parent);
		if (animator == NoDense)
		{
			ReportUnanimated(scene, entity);
			if (!parent.IsNull())
				m_Waiting.push_back(entity);
		}
		else if (const auto slot = Hold(scene, pools, parent, animator); slot != NoSlot)
		{
			attached.Slot = slot;
			attached.Joint = FindJoint(*m_Characters[slot].On, attachment);
			++m_Characters[slot].Holds;
		}
		if (attached.Joint == NoJoint)
			if (const auto* place = Find<ECS::JointPlaceComponent>(pools.Places, entity); place && !place->Character.IsNull())
				m_New.push_back(entity);
		m_Attached.push_back(attached);
		m_Drawn.push_back(0);
	}

	void Attachments::Drop(std::uint32_t at)
	{
		const auto attached = m_Attached[at];
		if (attached.Slot != NoSlot && --m_Characters[attached.Slot].Holds == 0)
		{
			auto& character = m_Characters[attached.Slot];
			m_SlotOf[ECS::Detail::EntityAccess::Index(character.Entity)] = NoSlot;
			character = {};
			m_FreeSlots.push_back(attached.Slot);
		}
		if (attached.Slot == NoSlot)
			std::erase(m_Waiting, attached.Entity);
		m_AttachedOf[ECS::Detail::EntityAccess::Index(attached.Entity)] = NoSlot;
		if (const auto last = m_Attached.size() - 1; at != last)
		{
			m_Attached[at] = m_Attached[last];
			m_Drawn[at] = m_Drawn[last];
			m_AttachedOf[ECS::Detail::EntityAccess::Index(m_Attached[at].Entity)] = at;
		}
		m_Attached.pop_back();
		m_Drawn.pop_back();
	}

	void Attachments::Remember(const Scene& scene, ECS::Registry& registry)
	{
		const auto attachments = registry.GetPool(ECS::ComponentTraits<ECS::JointAttachmentComponent>::Info);
		m_Entities.assign(attachments.Entities, attachments.Entities + attachments.Count);
		m_Revision = scene.GetHierarchyRevision();
		// Closed, so that whatever is written from now on stamps a later tick.
		m_Tick = registry.AdvanceChangeTick();
	}

	void Attachments::ResetNew(ECS::Registry& registry)
	{
		// No longer on a joint that can be found.
		for (const auto entity : m_New)
			if (auto* place = registry.TryGet<ECS::JointPlaceComponent>(entity))
				*place = {};
		m_New.clear();
	}

	void Attachments::Rebuild(const Scene& scene, ECS::Registry& registry)
	{
		for (const auto& character : m_Characters)
			if (!character.Entity.IsNull())
				m_SlotOf[ECS::Detail::EntityAccess::Index(character.Entity)] = NoSlot;
		for (const auto& attached : m_Attached)
			m_AttachedOf[ECS::Detail::EntityAccess::Index(attached.Entity)] = NoSlot;
		m_Attached.clear();
		m_Drawn.clear();
		m_Characters.clear();
		m_AnimatorOrder.clear();
		m_AnimatorValues = nullptr;
		m_FreeSlots.clear();
		m_Skeletons.clear();
		m_Waiting.clear();
		m_New.clear();
		m_Scene = &scene;
		m_Loading = false;
		MatchPlaces(scene, registry);
		const auto pools = GetPools(registry);
		for (std::size_t dense = 0; dense < pools.Attachments.Count; ++dense)
			if (const auto entity = pools.Attachments.Entities[dense]; scene.Owns(entity))
				Add(scene, pools, entity);
		ResetNew(registry);
		FindSteps(scene, registry, nullptr, true);
		Remember(scene, registry);
	}

	bool Attachments::CollidersChanged(ECS::Registry& registry) const noexcept
	{
		const auto colliders = registry.GetPool(ECS::ComponentTraits<ECS::ColliderComponent>::Info);
		if (colliders.Count != m_Colliders)
			return true;
		for (std::size_t dense = 0; dense < colliders.Count; ++dense)
			if (colliders.Ticks[dense] > m_StepsTick)
				return true;
		return false;
	}

	void Attachments::FindSteps(const Scene& scene, ECS::Registry& registry, JobSystem* workers, bool all)
	{
		const auto colliders = registry.GetPool(ECS::ComponentTraits<ECS::ColliderComponent>::Info);
		const auto& nodes = scene.m_Nodes;
		const auto held = [&](ECS::Entity entity) { return IndexOf(entity) != NoSlot; };
		// Calls visit(index) for each node below `root`, walked without a stack; false from visit stops.
		const auto below = [&](std::uint32_t root, const auto& visit)
		{
			for (auto at = nodes[root].FirstChild; at != Scene::NoNode;)
			{
				if (!visit(at))
					return;
				if (nodes[at].FirstChild != Scene::NoNode)
				{
					at = nodes[at].FirstChild;
					continue;
				}
				while (at != root && nodes[at].NextSibling == Scene::NoNode)
					at = ECS::Detail::EntityAccess::Index(nodes[at].Parent);
				if (at == root)
					return;
				at = nodes[at].NextSibling;
			}
		};
		const auto find = [&](Attached& attached) noexcept
		{
			const auto* node = scene.FindNode(attached.Entity);
			bool steps = attached.Asks;
			if (node)
			{
				// Another attachment above: what is drawn of the two is placed together, and both on the step.
				for (const auto* above = scene.FindNode(node->Parent); !steps && above; above = scene.FindNode(above->Parent))
					steps = held(above->Entity);
				// A collider on it or below it, or another attachment below it: the whole branch.
				const auto root = ECS::Detail::EntityAccess::Index(attached.Entity);
				steps = steps || FindDense(colliders, attached.Entity) != NoDense;
				if (!steps)
					below(root, [&](std::uint32_t at)
					{
						steps = FindDense(colliders, nodes[at].Entity) != NoDense || held(nodes[at].Entity);
						return !steps;
					});
			}
			attached.Steps = steps;
		};
		if (all)
			InPieces(workers, m_Attached.size(), Piece, [&](std::uint32_t, std::size_t begin, std::size_t end) noexcept
			{
				for (auto index = begin; index < end; ++index)
					find(m_Attached[index]);
			});
		else
		{
			// Colliders and the attachments already found stayed where they were: what came, and what got a parent since
			// the last look, can change only the attachments above and below them. One that went leaves those above it as
			// they were, which at worst steps an attachment that need not.
			m_Touched.clear();
			const auto touch = [&](ECS::Entity entity)
			{
				const auto root = ECS::Detail::EntityAccess::Index(entity);
				if (root >= nodes.size() || nodes[root].Entity != entity)
					return;
				for (auto at = root; at != Scene::NoNode && at < nodes.size() && !nodes[at].Entity.IsNull();
					at = nodes[at].Parent.IsNull() ? Scene::NoNode : ECS::Detail::EntityAccess::Index(nodes[at].Parent))
					if (const auto slot = IndexOf(nodes[at].Entity); slot != NoSlot)
						m_Touched.push_back(slot);
				below(root, [&](std::uint32_t at)
				{
					if (const auto slot = IndexOf(nodes[at].Entity); slot != NoSlot)
						m_Touched.push_back(slot);
					return true;
				});
			};
			const auto parents = registry.GetPool(ECS::ComponentTraits<ECS::ParentComponent>::Info);
			for (std::size_t dense = 0; dense < parents.Count; ++dense)
				if (parents.Ticks[dense] > m_StepsTick)
					touch(parents.Entities[dense]);
			for (const auto entity : m_Came)
				touch(entity);
			std::ranges::sort(m_Touched);
			m_Touched.erase(std::ranges::unique(m_Touched).begin(), m_Touched.end());
			for (const auto slot : m_Touched)
				find(m_Attached[slot]);
		}
		for (auto& character : m_Characters)
			character.Steps = 0;
		m_Stepping = 0;
		for (const auto& attached : m_Attached)
			if (attached.Steps)
			{
				++m_Stepping;
				if (attached.Slot != NoSlot)
					++m_Characters[attached.Slot].Steps;
			}
		m_Colliders = colliders.Count;
		m_StepsTick = registry.AdvanceChangeTick();
	}

	bool Attachments::Refresh(const Scene& scene, ECS::Registry& registry, JobSystem* workers)
	{
		const auto rebuild = [&] { Rebuild(scene, registry); return true; };
		if (m_Scene != &scene || m_Loading)
			return rebuild();
		// A skeleton that was loaded again has other joints.
		for (const auto& [id, rig] : m_Skeletons)
			if (const auto* lease = scene.FindAsset(id); !lease || lease->GetSkeleton() != rig->Whole)
				return rebuild();
		auto pools = GetPools(registry);
		// A parent that gains an animator takes it up.
		for (const auto entity : m_Waiting)
			if (const auto at = IndexOf(entity); at != NoSlot && Find<ECS::AnimatorComponent>(pools.Animators, m_Attached[at].Parent))
				return rebuild();

		// Attachments that went: gone from the pool or the scene. Those whose joint's name was written, or that got another
		// parent, are found again.
		m_Again.clear();
		const auto& attachments = pools.Attachments;
		const bool same = attachments.Count == m_Entities.size() &&
			std::equal(attachments.Entities, attachments.Entities + attachments.Count, m_Entities.begin());
		if (!same)
			for (const auto& attached : m_Attached)
				if (FindDense(attachments, attached.Entity) == NoDense || !scene.Owns(attached.Entity))
					m_Again.push_back(attached.Entity);
		for (std::uint32_t dense = 0; dense < attachments.Count; ++dense)
			if (attachments.Ticks[dense] > m_Tick && IndexOf(attachments.Entities[dense]) != NoSlot)
				m_Again.push_back(attachments.Entities[dense]);
		const bool reparented = scene.GetHierarchyRevision() != m_Revision;
		const auto& nodes = scene.m_Nodes;
		bool moved = false;
		if (reparented)
		{
			m_Moved.assign(m_Attached.size(), 0);
			InPieces(workers, m_Attached.size(), Piece, [&](std::uint32_t, std::size_t begin, std::size_t end) noexcept
			{
				for (auto index = begin; index < end; ++index)
				{
					// Read from the scene's nodes: one the scene released, or never owned, holds another entity.
					const auto& attached = m_Attached[index];
					const auto at = ECS::Detail::EntityAccess::Index(attached.Entity);
					if (at < nodes.size() && nodes[at].Entity == attached.Entity && nodes[at].Parent != attached.Parent)
						m_Moved[index] = 1;
				}
			});
			for (std::size_t index = 0; index < m_Moved.size(); ++index)
				if (m_Moved[index])
				{
					m_Again.push_back(m_Attached[index].Entity);
					moved = true;
				}
		}
		std::ranges::sort(m_Again, {}, [](ECS::Entity entity) { return ECS::Detail::EntityAccess::Index(entity); });
		m_Again.erase(std::ranges::unique(m_Again).begin(), m_Again.end());
		const bool changed = !same || !m_Again.empty();
		for (const auto entity : m_Again)
		{
			Drop(IndexOf(entity));
			// Its attachment was taken away: from now on it is an ordinary child.
			if (FindDense(attachments, entity) == NoDense)
				if (const auto* place = Find<ECS::JointPlaceComponent>(pools.Places, entity); place && !place->Character.IsNull())
					m_New.push_back(entity);
		}

		// Attachments that came, and those found again.
		m_Came.clear();
		if (changed)
		{
			for (std::uint32_t dense = 0; dense < attachments.Count; ++dense)
				if (const auto entity = attachments.Entities[dense]; IndexOf(entity) == NoSlot && scene.Owns(entity))
					m_Came.push_back(entity);
			for (const auto entity : m_Came)
				if (FindDense(pools.Places, entity) == NoDense)
					registry.Add(entity, ECS::JointPlaceComponent{});
			pools = GetPools(registry);
			for (const auto entity : m_Came)
				Add(scene, pools, entity);
		}
		ResetNew(registry);

		// Where each animator is: where it was, unless others came or went. Prepare checks that its skeleton is the same.
		// Walking every character is the cost here, so it is skipped while the animators' pool keeps its order and storage.
		pools = GetPools(registry);
		const auto& animators = pools.Animators;
		if (changed || animators.Values != m_AnimatorValues || animators.Count != m_AnimatorOrder.size() ||
			!std::equal(animators.Entities, animators.Entities + animators.Count, m_AnimatorOrder.begin()))
		{
			for (auto& character : m_Characters)
			{
				if (character.Entity.IsNull())
					continue;
				auto dense = character.AnimatorDense;
				if (dense >= animators.Count || animators.Entities[dense] != character.Entity)
					if ((dense = character.AnimatorDense = FindDense(animators, character.Entity)) == NoDense)
						return rebuild();
				character.Animator = &animators.At<const ECS::AnimatorComponent>(dense);
			}
			m_AnimatorOrder.assign(animators.Entities, animators.Entities + animators.Count);
			m_AnimatorValues = animators.Values;
		}
		// Every attachment is looked at again only when one got another parent or the colliders changed.
		if (const bool colliders = CollidersChanged(registry); changed || reparented || colliders)
			FindSteps(scene, registry, workers, moved || colliders);
		if (changed)
			Remember(scene, registry);
		else
			m_Revision = scene.GetHierarchyRevision();
		return changed;
	}

	Attachments::Rig* Attachments::FindRig(const Scene& scene, AssetId skeleton)
	{
		for (const auto& [id, rig] : m_Skeletons)
			if (id == skeleton)
				return rig;
		const auto* lease = scene.FindAsset(skeleton);
		if (!lease || !lease->GetSkeleton())
		{
			// Looked for again on the next step.
			m_Loading = true;
			return nullptr;
		}
		return m_Skeletons.emplace_back(skeleton, &FindRig(lease->GetSkeleton())).second;
	}

	bool Attachments::IsNew(const ECS::Detail::PoolView& places, const Attached& attached) const noexcept
	{
		if (attached.Joint == NoJoint || !attached.Steps)
			return false;
		const auto* place = Find<ECS::JointPlaceComponent>(places, attached.Entity);
		return place && (place->Character.Id != m_Characters[attached.Slot].Ref.Id || place->Name != attached.NameHash);
	}

	bool Attachments::AnyNew(ECS::Registry& registry) const noexcept
	{
		// A character given another skeleton is rebuilt, which can bring or clear a place.
		const bool other = std::ranges::any_of(m_Characters, [](const Character& character)
			{ return !character.Entity.IsNull() && character.Animator->Skeleton.Id != character.Skeleton; });
		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		return other || std::ranges::any_of(m_Attached, [&](const Attached& attached) { return IsNew(places, attached); });
	}

	void Attachments::OnlyNew(ECS::Registry& registry)
	{
		m_Wanted.assign(m_Characters.size(), 0);
		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		for (const auto& attached : m_Attached)
			if (IsNew(places, attached))
				m_Wanted[attached.Slot] = 1;
		for (std::size_t index = 0; index < m_Characters.size(); ++index)
			if (!m_Wanted[index])
				m_Characters[index].Request.Skeleton = nullptr;
	}


	bool Attachments::Prepare(const Scene& scene, ECS::Registry& registry)
	{
		for (auto& rig : m_Rigs)
			if (std::exchange(rig->Grown, false))
			{
				std::vector<std::uint32_t> joints;
				for (const auto& named : rig->Names)
					if (named.Joint != NoJoint)
						joints.push_back(named.Joint);
				rig->Chain = MakeJointChain(*rig->Whole, joints);
				rig->Clips.clear();
				rig->Graphs.clear();
			}
		m_StepClips.clear();
		const auto graphs = registry.GetPool(ECS::ComponentTraits<ECS::AnimationGraphComponent>::Info);
		std::uint32_t joints = 0;
		for (auto& character : m_Characters)
		{
			auto& request = character.Request;
			request = {};
			// A free slot.
			if (character.Entity.IsNull())
				continue;
			auto& rig = *character.On;
			rig.LastUsed = m_Step;
			const auto& animator = *character.Animator;
			// Another model's skeleton: its joints are found again.
			if (animator.Skeleton.Id != character.Skeleton)
				return false;
			// Nothing it holds is placed on the step.
			if (character.Steps == 0)
				continue;
			// Only names the skeleton does not have.
			if (!rig.Chain.Skeleton)
				continue;
			request.Entity = character.Entity;
			request.Skeleton = &rig.Chain.Skeleton;
			character.FirstJoint = joints;
			joints += static_cast<std::uint32_t>(rig.Chain.Skeleton->Joints.size());
			character.Play = character.FadePlay = nullptr;
			const auto* states = Find<ECS::AnimationGraphComponent>(graphs, character.Entity);
			if (const auto* graph = states ? FindGraph(scene, rig, states->Graph.Id) : nullptr)
			{
				request.Graph = &graph->Clips;
				request.GraphOn = &graph->On;
				request.States = states;
				request.Speed = animator.Speed;
				continue;
			}
			if ((character.Play = FindStepClip(scene, rig, animator.Clip.Id).Bound))
			{
				request.Binding = &*character.Play->On;
				request.Clip = character.Play->Clip.get();
			}
			if (animator.FadeLength > 0.0f)
				if ((character.FadePlay = FindStepClip(scene, rig, animator.FadeFrom.Id).Bound))
				{
					request.FadeBinding = &*character.FadePlay->On;
					request.FadeFrom = character.FadePlay->Clip.get();
				}
			SetTimes(request, animator, 0.0f);
		}
		m_Joints.resize(joints);
		return true;
	}

	void Attachments::Keep(const Rig& rig, BoundClip& bound)
	{
		const auto& clip = *bound.Clip;
		const auto& binding = *bound.On;
		if (clip.Compressed.Empty())
			return;
		for (std::uint16_t track = 0; track < binding.Targets.size(); ++track)
			if (binding.Targets[track] != ClipBinding::NoTarget)
				bound.Tracks.push_back(track);
		const auto frames = std::max(clip.Compressed.FrameCount(), 1u);
		const auto sampleTime = [&](std::uint32_t frame)
		{
			return frame + 1 < frames ? frame / ClipSampleRate : clip.Compressed.Duration();
		};
		std::vector<JointPose> sampled(clip.Compressed.JointCount());
		bound.Frames.resize(static_cast<std::size_t>(frames) * bound.Tracks.size());
		for (std::uint32_t frame = 0; frame < frames; ++frame)
		{
			clip.Compressed.Sample(sampleTime(frame), sampled, binding.Wanted);
			for (std::size_t index = 0; index < bound.Tracks.size(); ++index)
				bound.Frames[frame * bound.Tracks.size() + index] = sampled[bound.Tracks[index]];
		}

		// The held joints in the model at HeldSampleRate, as PoseChain poses them: samples before the clip's end, then one
		// at its end.
		if (bound.Tracks.empty() || !rig.Chain.Skeleton)
			return;
		const auto& chain = *rig.Chain.Skeleton;
		for (const auto& named : rig.Names)
			if (named.Joint != NoJoint && named.Joint < rig.Chain.Places.size())
				if (const auto place = rig.Chain.Places[named.Joint];
					place != ClipBinding::NoTarget && std::ranges::find(bound.Held, place) == bound.Held.end())
					bound.Held.push_back(place);
		const bool moves = !clip.Path.Samples.empty() && clip.Path.Joint < binding.Targets.size() &&
			binding.Targets[clip.Path.Joint] != ClipBinding::NoTarget;
		bound.Variants = moves ? 2 : 1;
		const float length = clip.Compressed.Duration();
		std::uint32_t inner = 0;
		if (length > 0.0f)
		{
			inner = static_cast<std::uint32_t>(std::ceil(length * HeldSampleRate));
			while (inner > 0 && static_cast<float>(inner) / HeldSampleRate >= length)
				--inner;
		}
		const std::uint32_t held = length > 0.0f ? inner + 2 : 1;
		std::vector<JointPose> poses(chain.Joints.size());
		std::vector<Mat4> models(chain.Joints.size());
		bound.HeldFrames.resize(static_cast<std::size_t>(held) * bound.Variants * bound.Held.size());
		auto* out = bound.HeldFrames.data();
		for (std::uint32_t frame = 0; frame < held; ++frame)
		{
			const float time = frame + 1 < held ? frame / HeldSampleRate : length;
			clip.Compressed.Sample(time, sampled, binding.Wanted);
			for (std::uint32_t variant = 0; variant < bound.Variants; ++variant)
			{
				for (std::size_t joint = 0; joint < poses.size(); ++joint)
					poses[joint] = chain.Joints[joint].Rest;
				for (const auto track : bound.Tracks)
					poses[binding.Targets[track]] = sampled[track];
				if (variant == 1)
					HoldInPlace(clip, binding, time, poses);
				JointModelMatrices(chain, poses, models);
				for (const auto joint : bound.Held)
					if (!Decompose(models[joint], *out++))
					{
						// Posed as the chain is, on every step.
						bound.Held.clear();
						bound.HeldFrames.clear();
						return;
					}
			}
		}
	}

	void Attachments::PlayHeld(const BoundClip& bound, float time, bool inPlace, std::span<Mat4> joints) noexcept
	{
		const auto count = bound.Held.size();
		const auto stride = count * bound.Variants;
		const auto frames = bound.HeldFrames.size() / stride;
		const auto [frame, share] = SampleInterval(*bound.Clip, frames, time, HeldSampleRate);
		const auto variant = inPlace && bound.Variants > 1 ? count : 0;
		const auto* from = bound.HeldFrames.data() + frame * stride + variant;
		const auto* to = frames >= 2 ? from + stride : from;
		for (std::size_t index = 0; index < count; ++index)
		{
			JointPose pose;
			pose.Position = from[index].Position + (to[index].Position - from[index].Position) * share;
			pose.Scale = from[index].Scale + (to[index].Scale - from[index].Scale) * share;
			pose.Rotation = Nlerp(from[index].Rotation, to[index].Rotation, share);
			joints[bound.Held[index]] = JointPoseMatrix(pose);
		}
	}

	void Attachments::Play(const BoundClip& bound, float time, bool inPlace, std::span<JointPose> poses) noexcept
	{
		if (bound.Tracks.empty())
			return;
		SampleKept(*bound.Clip, *bound.On, { bound.Tracks, bound.Frames }, time, poses);
		if (inPlace)
			HoldInPlace(*bound.Clip, *bound.On, time, poses);
	}

	void Attachments::PoseChain(const Character& character, std::span<JointPose> scratch, std::span<Mat4> joints) const noexcept
	{
		const auto& request = character.Request;
		const auto& skeleton = **request.Skeleton;
		const auto count = skeleton.Joints.size();
		const auto rest = [&skeleton](std::span<JointPose> poses)
		{
			for (std::size_t joint = 0; joint < poses.size(); ++joint)
				poses[joint] = skeleton.Joints[joint].Rest;
		};
		const auto poses = scratch.first(count);
		rest(poses);
		if (character.Play)
			Play(*character.Play, request.Time, request.InPlace, poses);
		if (!character.FadePlay || request.Weight >= 1.0f)
			return JointModelMatrices(skeleton, poses, joints);
		const auto from = scratch.subspan(count, count);
		rest(from);
		Play(*character.FadePlay, request.FadeTime, request.InPlace, from);
		BlendPoses(from, poses, request.Weight);
		JointModelMatrices(skeleton, from, joints);
	}

	void Attachments::MatchPlaces(const Scene& scene, ECS::Registry& registry)
	{
		m_New.clear();
		auto attachments = registry.GetPool(ECS::ComponentTraits<ECS::JointAttachmentComponent>::Info);
		auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		for (std::size_t dense = 0; dense < attachments.Count; ++dense)
			if (const auto entity = attachments.Entities[dense]; FindDense(places, entity) == NoDense && scene.Owns(entity))
				m_New.push_back(entity);
		for (const auto entity : m_New)
			registry.Add(entity, ECS::JointPlaceComponent{});
		m_New.clear();
		attachments = registry.GetPool(ECS::ComponentTraits<ECS::JointAttachmentComponent>::Info);
		places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		const auto tick = registry.GetChangeTick();
		for (std::uint32_t dense = 0; dense < places.Count; ++dense)
		{
			const auto entity = places.Entities[dense];
			auto& place = places.At<ECS::JointPlaceComponent>(dense);
			// The attachment was taken away: from now on it is an ordinary child.
			if (!place.Character.IsNull() && FindDense(attachments, entity) == NoDense && scene.Owns(entity))
			{
				places.Ticks[dense] = tick;
				place = {};
			}
		}
	}

	void Attachments::PoseOnStep(JobSystem* workers)
	{
		// A graph blends several clips over the whole chain, so its characters get pieces of their own: together in one
		// ordinary piece, as they are when a scene makes them one after another, one worker would pose them all while the
		// others wait.
		m_Graphed.clear();
		for (std::uint32_t index = 0; index < m_Characters.size(); ++index)
			if (m_Characters[index].Request.Skeleton && m_Characters[index].Request.Graph)
				m_Graphed.push_back(index);
		const auto graphPieces = (m_Graphed.size() + GraphChunk - 1) / GraphChunk;
		const auto pieces = graphPieces + (m_Characters.size() + Chunk - 1) / Chunk;
		// It grows here, so the workers never allocate.
		if (m_Scratch.size() < pieces * CharacterScratchPoses)
			m_Scratch.resize(pieces * CharacterScratchPoses);
		const auto pose = [&](std::uint32_t piece) noexcept
		{
			const auto scratch = std::span(m_Scratch).subspan(piece * CharacterScratchPoses, CharacterScratchPoses);
			// The graphs' pieces come first, so the workers start on them.
			const bool graphs = piece < graphPieces;
			const auto size = graphs ? GraphChunk : Chunk;
			const auto first = (graphs ? piece : piece - graphPieces) * size;
			const auto last = std::min(first + size, graphs ? m_Graphed.size() : m_Characters.size());
			for (auto at = first; at < last; ++at)
			{
				const auto& character = m_Characters[graphs ? m_Graphed[at] : at];
				const auto& request = character.Request;
				if (!request.Skeleton || (request.Graph != nullptr) != graphs)
					continue;
				const auto joints = std::span(m_Joints).subspan(character.FirstJoint, (*request.Skeleton)->Joints.size());
				// A graph's states play through the graph; one clip, from its kept places of the held joints; a fade, from the
				// chain's own samples.
				if (graphs)
					PoseCharacter(request, scratch, joints);
				else if (character.Play && !character.Play->Held.empty() && (!character.FadePlay || request.Weight >= 1.0f))
					PlayHeld(*character.Play, request.Time, request.InPlace, joints);
				else
					PoseChain(character, scratch, joints);
			}
		};
		if (workers && pieces > 1)
			workers->ParallelFor(static_cast<std::uint32_t>(pieces), pose);
		else
			for (std::uint32_t piece = 0; piece < pieces; ++piece)
				pose(piece);
	}

	void Attachments::Step(Scene& scene, ECS::Registry& registry, JobSystem* workers, bool onlyNew)
	{
		if (registry.Count<ECS::JointAttachmentComponent>() == 0 && registry.Count<ECS::JointPlaceComponent>() == 0)
		{
			m_Attached.clear();
			m_Characters.clear();
			m_Scene = nullptr;
			return;
		}
		++m_Step;
		// Before the physics step only what changed since the last step is placed, and nothing changed when it still holds.
		if (!Refresh(scene, registry, workers) && onlyNew)
			return;
		// Nothing is placed on the step: the rigs that characters use are kept, and another skeleton is found again.
		if (m_Stepping == 0)
		{
			bool other = false;
			for (const auto& character : m_Characters)
				if (!character.Entity.IsNull())
				{
					character.On->LastUsed = m_Step;
					other = other || character.Animator->Skeleton.Id != character.Skeleton;
				}
			if (other)
				Rebuild(scene, registry);
			if (m_Stepping == 0)
				return;
		}
		// Units that fall or arrive change the attachments, but seldom bring one the step places.
		if (onlyNew && !AnyNew(registry))
			return;
		if (!Prepare(scene, registry))
		{
			Rebuild(scene, registry);
			Prepare(scene, registry);
		}
		if (onlyNew)
			OnlyNew(registry);

		PoseOnStep(workers);

		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		const auto tick = registry.GetChangeTick();
		InPieces(workers, m_Attached.size(), Piece, [&](std::uint32_t, std::size_t begin, std::size_t end) noexcept
		{
			for (auto index = begin; index < end; ++index)
			{
				const auto& attached = m_Attached[index];
				if (attached.Joint == NoJoint || !attached.Steps)
					continue;
				const auto& character = m_Characters[attached.Slot];
				if (!character.Request.Skeleton)
					continue;
				const auto& joint = m_Joints[character.FirstJoint + character.On->Chain.Places[attached.Joint]];
				const auto dense = FindDense(places, attached.Entity);
				if (dense == NoDense)
					continue;
				auto& place = places.At<ECS::JointPlaceComponent>(dense);
				// Only a joint that moved marks the entity as changed.
				if (Same(place.Joint, joint) && Same(place.Stepped, joint) && place.Character.Id == character.Ref.Id &&
					place.Name == attached.NameHash)
					continue;
				places.Ticks[dense] = tick;
				place.Joint = place.Stepped = joint;
				place.Character = character.Ref;
				place.Name = attached.NameHash;
			}
		});

		const auto unused = [this](std::uint64_t last) { return m_Step - last > KeptSteps; };
		std::erase_if(m_Skeletons, [&](const auto& skeleton) { return unused(skeleton.second->LastUsed); });
		std::erase_if(m_Rigs, [&](const auto& rig) { return unused(rig->LastUsed); });
		for (auto& rig : m_Rigs)
		{
			std::erase_if(rig->Graphs, [&](const BoundGraph& graph) { return unused(graph.LastUsed); });
			std::erase_if(rig->Clips, [&](const BoundClip& clip) { return unused(clip.LastUsed); });
		}
	}

	Attachments::Drawn Attachments::Draw(const Scene& scene, ECS::Registry& registry, const PoseStore& poses,
		JobSystem* workers)
	{
		if (registry.Count<ECS::JointAttachmentComponent>() == 0)
		{
			if (!m_HeldEntities.empty())
			{
				m_HeldEntities.clear();
				m_HeldJoints.clear();
				++m_HeldRevision;
			}
			return {};
		}
		Refresh(scene, registry, workers);
		const auto posed = poses.GetPosed();
		for (std::uint32_t index = 0; index < posed.size(); ++index)
		{
			const auto entity = ECS::Detail::EntityAccess::Index(posed[index].Entity);
			if (entity >= m_PosedOf.size())
				m_PosedOf.resize(entity + 1, 0);
			m_PosedOf[entity] = index + 1;
		}
		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		const auto worlds = registry.GetPool(ECS::ComponentTraits<ECS::WorldTransformComponent>::Info);
		const auto transforms = registry.GetPool(ECS::ComponentTraits<ECS::TransformComponent>::Info);
		const auto tick = registry.GetChangeTick();
		m_Drawn.resize(m_Attached.size(), NotDrawn);
		if (m_HeldEntities.size() != m_Attached.size())
		{
			m_HeldEntities.resize(m_Attached.size());
			m_HeldJoints.resize(m_Attached.size());
			++m_HeldRevision;
		}
		std::atomic<bool> moved = false, placed = false, regrouped = false;
		InPieces(workers, m_Attached.size(), Piece, [&](std::uint32_t, std::size_t begin, std::size_t end) noexcept
		{
			bool anyMoved = false, anyPlaced = false, anyRegrouped = false;
			for (auto index = begin; index < end; ++index)
			{
				const auto& attached = m_Attached[index];
				// Which entity the renderer draws at m_HeldJoints[index] this frame, if any.
				ECS::Entity held;
				const auto hold = [&]
				{
					if (!(m_HeldEntities[index] == held))
					{
						m_HeldEntities[index] = held;
						anyRegrouped = true;
					}
				};
				const auto dense = FindDense(places, attached.Entity);
				const Mat4* drawnJoint = nullptr;
				if (dense != NoDense && attached.Joint != NoJoint)
				{
					// The joint in the pose that is drawn, if its character has one.
					const auto& character = m_Characters[attached.Slot];
					const auto at = ECS::Detail::EntityAccess::Index(character.Entity);
					if (at < m_PosedOf.size() && m_PosedOf[at] != 0)
						if (const auto& drawn = posed[m_PosedOf[at] - 1];
							drawn.Entity == character.Entity && *drawn.Skeleton == character.On->Whole)
							drawnJoint = &drawn.Joints[attached.Joint];
				}
				const auto* node = drawnJoint ? scene.FindNode(attached.Entity) : nullptr;
				if (!node)
				{
					hold();
					continue;
				}
				auto& place = places.At<ECS::JointPlaceComponent>(dense);
				const auto& joint = *drawnJoint;
				const auto& character = m_Characters[attached.Slot];
				// Before the first step, as while editing, the drawn pose is all there is, and it stays.
				const bool unstepped = attached.Steps && place.Character.IsNull();
				if (unstepped && !Same(place.Joint, joint))
				{
					places.Ticks[dense] = tick;
					place.Joint = joint;
					anyPlaced = true;
				}
				// One without children, on a character no joint holds, is drawn at the joint by the renderer, after its
				// character's place (docs/CrowdsDesign.md, section 18): only the joint is written here.
				if (node->FirstChild == Scene::NoNode && FindDense(worlds, attached.Entity) != NoDense &&
					FindDense(worlds, character.Entity) != NoDense && FindDense(transforms, attached.Entity) != NoDense &&
					!Find<ECS::JointPlaceComponent>(places, character.Entity))
				{
					held = attached.Entity;
					hold();
					m_HeldJoints[index] = joint;
					// One the step does not place keeps the last drawn joint, which the world pass places it at whenever
					// its character moves; a new one is placed there at once.
					if (!attached.Steps)
					{
						if (!(place.Character == character.Ref) || place.Name != attached.NameHash)
						{
							places.Ticks[dense] = tick;
							anyPlaced = true;
						}
						place.Joint = joint;
						place.Stepped = joint;
						place.Character = character.Ref;
						place.Name = attached.NameHash;
					}
					continue;
				}
				hold();
				if (unstepped || (attached.Steps && Same(place.Joint, joint)))
					continue;
				// With its whole branch below. One the step places is moved unstamped, as are the worlds' inputs below:
				// Restore puts the step's back before any world pass reads them. One the step does not place keeps what is
				// drawn, so its change is stamped, for what places the branch from its joint place (the render world).
				if (!attached.Steps)
				{
					if (!Same(place.Joint, joint))
						places.Ticks[dense] = tick;
					place.Stepped = joint;
					place.Character = character.Ref;
					place.Name = attached.NameHash;
				}
				else
					anyMoved = true;
				place.Joint = joint;
				m_Drawn[index] = attached.Steps ? DrawnBranch : KeptBranch;
			}
			if (anyMoved)
				moved.store(true, std::memory_order_relaxed);
			if (anyPlaced)
				placed.store(true, std::memory_order_relaxed);
			if (anyRegrouped)
				regrouped.store(true, std::memory_order_relaxed);
		});
		for (const auto& drawn : posed)
			m_PosedOf[ECS::Detail::EntityAccess::Index(drawn.Entity)] = 0;
		if (regrouped.load(std::memory_order_relaxed))
			++m_HeldRevision;
		DrawBranches(scene, registry);
		return { moved.load(std::memory_order_relaxed), placed.load(std::memory_order_relaxed) };
	}

	void Attachments::DrawBranches(const Scene& scene, ECS::Registry& registry)
	{
		m_Branches.clear();
		for (std::uint32_t index = 0; index < m_Drawn.size(); ++index)
			if (m_Drawn[index] == DrawnBranch || m_Drawn[index] == KeptBranch)
				m_Branches.push_back(index);
		if (m_Branches.empty())
			return;
		// Outer branches first: a rider a horse holds moves before the sword the rider holds.
		const auto depth = [&](std::uint32_t index) { return scene.FindNode(m_Attached[index].Entity)->Depth; };
		std::ranges::stable_sort(m_Branches, {}, depth);
		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		const auto worlds = registry.GetPool(ECS::ComponentTraits<ECS::WorldTransformComponent>::Info);
		const auto transforms = registry.GetPool(ECS::ComponentTraits<ECS::TransformComponent>::Info);
		const auto tick = registry.GetChangeTick();
		for (const auto index : m_Branches)
		{
			// What the step does not place keeps what is drawn, and has nothing to put back.
			const bool save = m_Drawn[index] == DrawnBranch;
			if (!save)
				m_Drawn[index] = NotDrawn;
			const auto root = static_cast<std::uint32_t>(scene.FindNode(m_Attached[index].Entity) - scene.m_Nodes.data());
			m_Walk.assign(1, root);
			// Each entity is placed as the world pass would place it, from its parent's world as drawn.
			while (!m_Walk.empty())
			{
				const auto& node = scene.m_Nodes[m_Walk.back()];
				m_Walk.pop_back();
				const auto world = FindDense(worlds, node.Entity);
				const auto parent = node.Parent.IsNull() ? NoDense : FindDense(worlds, node.Parent);
				const auto local = FindDense(transforms, node.Entity);
				// One without a world or transform places nothing below it either.
				if (world == NoDense || parent == NoDense || local == NoDense)
					continue;
				auto parentWorld = worlds.At<const ECS::WorldTransformComponent>(parent).World;
				if (const auto* place = Find<ECS::JointPlaceComponent>(places, node.Entity))
					parentWorld = parentWorld * place->Joint;
				auto& value = worlds.At<ECS::WorldTransformComponent>(world).World;
				if (save)
					m_SavedBranches.emplace_back(node.Entity, value);
				value = Scene::ComposeLocal(parentWorld, transforms.At<const ECS::TransformComponent>(local));
				worlds.Ticks[world] = tick;
				for (auto child = node.FirstChild; child != Scene::NoNode; child = scene.m_Nodes[child].NextSibling)
					m_Walk.push_back(child);
			}
		}
	}

	void Attachments::Restore(const Scene& scene, ECS::Registry& registry, JobSystem* workers)
	{
		const auto places = registry.GetPool(ECS::ComponentTraits<ECS::JointPlaceComponent>::Info);
		const auto worlds = registry.GetPool(ECS::ComponentTraits<ECS::WorldTransformComponent>::Info);
		const auto tick = registry.GetChangeTick();
		// The last written first, so an entity placed twice ends where it was before either.
		for (auto saved = m_SavedBranches.rbegin(); saved != m_SavedBranches.rend(); ++saved)
			if (const auto world = scene.Owns(saved->first) ? FindDense(worlds, saved->first) : NoDense; world != NoDense)
			{
				worlds.At<ECS::WorldTransformComponent>(world).World = saved->second;
				worlds.Ticks[world] = tick;
			}
		m_SavedBranches.clear();
		InPieces(workers, std::min(m_Drawn.size(), m_Attached.size()), Piece,
			[&](std::uint32_t, std::size_t begin, std::size_t end) noexcept
		{
			for (auto index = begin; index < end; ++index)
			{
				const auto drawn = std::exchange(m_Drawn[index], NotDrawn);
				if (drawn == NotDrawn)
					continue;
				const auto entity = m_Attached[index].Entity;
				if (!scene.Owns(entity))
					continue;
				if (const auto dense = FindDense(places, entity); dense != NoDense)
				{
					auto& place = places.At<ECS::JointPlaceComponent>(dense);
					place.Joint = place.Stepped;
				}
			}
		});
	}
}
