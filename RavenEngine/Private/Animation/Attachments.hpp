#pragma once

#include "Animation/Animators.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Math/Transform.hpp"

#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

namespace Raven
{
	class JobSystem;
	class Scene;
	namespace ECS
	{
		class Registry;
	}

	// The part of a skeleton that decides where some of its joints are: those joints and everything above them. Posing it
	// gives those joints the places they have in the whole pose, without sampling the rest of the character.
	struct JointChain
	{
		std::shared_ptr<const ModelSkeleton> Skeleton;
		// Per joint of the whole skeleton its index in the chain, or ClipBinding::NoTarget.
		std::vector<std::uint16_t> Places;
	};

	RAVEN_API JointChain MakeJointChain(const ModelSkeleton& skeleton, std::span<const std::uint32_t> joints);
	// What `whole`, a clip bound to the whole skeleton, does on the chain.
	RAVEN_API ClipBinding BindToChain(const ClipBinding& whole, const JointChain& chain);

	// Finds the joints that hold entities (JointAttachmentComponent; docs/CharactersDesign.md, CH4) and writes them into
	// each one's JointPlaceComponent, which the scene places the entity by: once in the fixed step, from the pose the
	// character's whole graph gives at that step, so that rules do not depend on what is drawn, and once a frame, from
	// the pose that is drawn. What is held without children is drawn at that joint by the renderer, which places it
	// after its character (GetHeld; docs/CrowdsDesign.md, section 18). For the rest it writes the world transforms of the
	// held branch itself, as the world pass would, and puts them back after drawing (section 14).
	class Attachments
	{
	public:
		// After StepAnimators, for every attachment; and with `onlyNew` before the physics step, for those that have no step
		// yet, whose colliders would otherwise begin at the character's feet.
		RAVEN_API void Step(Scene& scene, ECS::Registry& registry, JobSystem* workers = nullptr, bool onlyNew = false);
		// What Draw changed.
		struct Drawn
		{
			// Held entities, and what they hold, are where the drawn pose has them, which Restore undoes.
			bool Moved = false;
			// Entities without a step yet (as while editing) took the drawn pose for good; their world transforms are
			// then to be updated.
			bool Placed = false;
		};
		// After PoseStore::Update, for the frame, after the world transforms are up to date.
		RAVEN_API Drawn Draw(const Scene& scene, ECS::Registry& registry, const PoseStore& poses, JobSystem* workers = nullptr);
		// After the frame was drawn, back to the last step's places and world transforms, before any world pass.
		RAVEN_API void Restore(const Scene& scene, ECS::Registry& registry, JobSystem* workers = nullptr);
		// What the renderer draws at a joint, as of the last Draw: per position the held entity (null for none) and its
		// joint in the drawn pose, in its character's model. The revision changes when the entities do.
		struct Held
		{
			std::span<const ECS::Entity> Entities;
			std::span<const Mat4> Joints;
			std::uint64_t Revision = 0;
		};
		Held GetHeld() const noexcept { return { m_HeldEntities, m_HeldJoints, m_HeldRevision }; }

	private:
		static constexpr std::uint32_t NoJoint = 0xffffffffu;

		struct NamedJoint
		{
			std::array<char, ECS::JointAttachmentComponent::MaxJointName> Name{};
			// In the whole skeleton; NoJoint for a name it does not have.
			std::uint32_t Joint = NoJoint;
		};
		struct BoundClip
		{
			// Kept, so that a reloaded clip never reuses a cached address.
			std::shared_ptr<const AnimationClip> Clip;
			// Without one the clip was refused, and the joint rests, as the whole character does.
			std::optional<ClipBinding> On;
			// The clip's samples of the chain's joints, decoded once: the clip tracks that have a joint on the chain, and per
			// sample one pose for each of them. A step interpolates two of them instead of decoding the whole skeleton.
			std::vector<std::uint16_t> Tracks;
			std::vector<JointPose> Frames;
			// Where the clip alone puts the rig's held joints at each sample, in the model: per sample, Variants runs (the
			// second held in place) of one transform per joint in Held, a chain index. A step of a character that plays
			// only this clip interpolates two of them instead of posing the chain (docs/CrowdsDesign.md, section 14).
			// Empty when the clip has nothing on the chain, or a joint's transform does not split into scale, rotation and
			// position.
			std::vector<std::uint16_t> Held;
			std::vector<JointPose> HeldFrames;
			std::uint32_t Variants = 1;
			std::uint64_t LastUsed = 0;
		};
		struct BoundGraph
		{
			std::shared_ptr<const AnimationGraph> Source;
			GraphClips Clips;
			GraphBinding On;
			std::uint64_t LastUsed = 0;
		};
		// The joints wanted of one skeleton, with what plays on their chain.
		struct Rig
		{
			std::shared_ptr<const ModelSkeleton> Whole;
			std::vector<NamedJoint> Names;
			JointChain Chain;
			// A joint was added that Chain does not have yet.
			bool Grown = false;
			std::list<BoundClip> Clips;
			std::list<BoundGraph> Graphs;
			std::uint64_t LastUsed = 0;
		};
		static constexpr std::uint32_t NoSlot = 0xffffffffu;

		// An entity with a JointAttachmentComponent, as found at the last rebuild. Kept while it checks out, so a steady scene
		// is looked through once, not on every step and frame.
		struct Attached
		{
			ECS::Entity Entity;
			// Its parent, which needs an AnimatorComponent to hold it.
			ECS::Entity Parent;
			std::array<char, ECS::JointAttachmentComponent::MaxJointName> Name{};
			std::uint64_t NameHash = 0;
			// Its character in m_Characters, and the joint in the whole skeleton; NoSlot and NoJoint when it has none.
			std::uint32_t Slot = NoSlot;
			std::uint32_t Joint = NoJoint;
			// Its PlaceOnStep, and whether the step places it (FindSteps).
			bool Asks = false;
			bool Steps = false;
		};
		struct Character
		{
			ECS::Entity Entity;
			ECS::EntityRef Ref;
			AssetId Skeleton;
			// Read again on every step and frame, and where it is in its pool.
			const ECS::AnimatorComponent* Animator = nullptr;
			std::uint32_t AnimatorDense = 0;
			Rig* On = nullptr;
			PoseRequest Request;
			// What it plays when it has no graph, and the clip it fades from.
			const BoundClip* Play = nullptr;
			const BoundClip* FadePlay = nullptr;
			// In m_Joints, one per joint of the chain.
			std::uint32_t FirstJoint = 0;
			// How many attachments it holds; its slot is free at none. Of them, how many the step places: it is posed on the
			// step only for those.
			std::uint32_t Holds = 0;
			std::uint32_t Steps = 0;
		};
		// A clip a rig plays in this step: looked up once for all the characters that play it.
		struct StepClip
		{
			Rig* On = nullptr;
			AssetId Id;
			const AnimationClip* Clip = nullptr;
			// Null when the clip was refused.
			const BoundClip* Bound = nullptr;
		};

		// Reports once that the entity's parent has no AnimatorComponent.
		void ReportUnanimated(const Scene& scene, ECS::Entity entity);
		Rig& FindRig(const std::shared_ptr<const ModelSkeleton>& skeleton);
		// The rig of a loaded skeleton asset, once a rebuild; null, and looked for again, while it loads.
		Rig* FindRig(const Scene& scene, AssetId skeleton);
		// The joint of that name in the whole skeleton, reported once and NoJoint when it has none.
		std::uint32_t FindJoint(Rig& rig, const ECS::JointAttachmentComponent& attachment);
		// The clip on the rig's chain, null when it was refused.
		const BoundClip* Bind(Rig& rig, const std::shared_ptr<const AnimationClip>& clip);
		// Decodes the samples of the chain's joints, and places the rig's held joints at each.
		static void Keep(const Rig& rig, BoundClip& bound);
		// Puts the clip's pose at `time` on the chain's joints it names, as SampleBound and HoldInPlace would.
		static void Play(const BoundClip& bound, float time, bool inPlace, std::span<JointPose> poses) noexcept;
		// The held joints for a character that plays only `bound`, from its kept places: within about a centimetre of what
		// posing the chain gives.
		static void PlayHeld(const BoundClip& bound, float time, bool inPlace, std::span<Mat4> joints) noexcept;
		// The chain's joints for a character that plays clips without a graph, as PoseCharacter gives them.
		void PoseChain(const Character& character, std::span<JointPose> scratch, std::span<Mat4> joints) const noexcept;
		// Poses the joints the step places for every character with a request, on the workers.
		void PoseOnStep(JobSystem* workers);
		// The clip `id` and its binding to the rig's chain, once a step.
		const StepClip& FindStepClip(const Scene& scene, Rig& rig, AssetId id);
		const BoundGraph* FindGraph(const Scene& scene, Rig& rig, AssetId graph);
		// The pools an update reads, valid until the next structural change.
		struct Pools
		{
			ECS::Detail::PoolView Attachments;
			ECS::Detail::PoolView Places;
			ECS::Detail::PoolView Animators;
		};
		static Pools GetPools(ECS::Registry& registry);
		// The attachment's place in m_Attached, or NoSlot.
		std::uint32_t IndexOf(ECS::Entity entity) const noexcept;
		// The character's slot in m_Characters, given one when it has none; NoSlot while its skeleton loads.
		std::uint32_t Hold(const Scene& scene, const Pools& pools, ECS::Entity character, std::uint32_t animator);
		// Finds the character and joint of an attachment the scene owns, which has a JointPlaceComponent.
		void Add(const Scene& scene, const Pools& pools, ECS::Entity entity);
		// Forgets the attachment at `at`, and its character when it holds nothing else.
		void Drop(std::uint32_t at);
		// What the attachments are now, so the next update looks only at what changes after.
		void Remember(const Scene& scene, ECS::Registry& registry);
		// Puts back the places of the entities in m_New.
		void ResetNew(ECS::Registry& registry);
		// Looks through every attachment again.
		void Rebuild(const Scene& scene, ECS::Registry& registry);
		// Follows what changed since the last update: attachments that came or went, joints renamed, other parents; all of
		// them again only when a skeleton or animator changed under them. True when an attachment changed. Reads every
		// character's AnimatorComponent again.
		bool Refresh(const Scene& scene, ECS::Registry& registry, JobSystem* workers);
		// Rebuilds what grew, and fills in what each character plays; false when a character's skeleton is another.
		bool Prepare(const Scene& scene, ECS::Registry& registry);
		// Places the attachments Draw left with DrawnBranch or KeptBranch, and everything below them.
		void DrawBranches(const Scene& scene, ECS::Registry& registry);
		// Whether colliders came, went or changed since FindSteps last looked.
		bool CollidersChanged(ECS::Registry& registry) const noexcept;
		// Finds which attachments the step places: those that ask, have a collider on them or below them, or have another
		// attachment above or below them; and counts them per character. Without `all`, only around what came or got a
		// parent since the last look.
		void FindSteps(const Scene& scene, ECS::Registry& registry, JobSystem* workers, bool all);
		// Before the physics step: leaves out the characters whose attachments all have a place on them already.
		void OnlyNew(ECS::Registry& registry);
		// Whether an attachment the step places has no place on its character yet; AnyNew, whether any has, or a character
		// has another skeleton.
		bool IsNew(const ECS::Detail::PoolView& places, const Attached& attached) const noexcept;
		bool AnyNew(ECS::Registry& registry) const noexcept;
		// Gives every attachment a JointPlaceComponent, and puts those without an attachment back.
		void MatchPlaces(const Scene& scene, ECS::Registry& registry);

		std::vector<std::unique_ptr<Rig>> m_Rigs;
		// Kept between steps, so a steady scene allocates nothing (docs/CodingRules.md, rule 8).
		std::vector<ECS::Entity> m_New;
		std::vector<Attached> m_Attached;
		std::vector<Character> m_Characters;
		// The animators' pool as the characters last found their animators in it: its entities in order, and its storage.
		std::vector<ECS::Entity> m_AnimatorOrder;
		const std::byte* m_AnimatorValues = nullptr;
		// What the last update saw: the scene and its hierarchy's revision, the registry's attachments in their pool's order
		// and the change tick it closed, and whether a skeleton was still loading.
		const Scene* m_Scene = nullptr;
		std::uint64_t m_Revision = 0;
		std::vector<ECS::Entity> m_Entities;
		std::uint32_t m_Tick = 0;
		bool m_Loading = false;
		// Attachments whose parent has no animator yet.
		std::vector<ECS::Entity> m_Waiting;
		// The entity index of an attachment to its place in m_Attached, and of a character to its slot in m_Characters; NoSlot
		// elsewhere. Slots of characters that hold nothing more are free for others.
		std::vector<std::uint32_t> m_AttachedOf;
		std::vector<std::uint32_t> m_SlotOf;
		std::vector<std::uint32_t> m_FreeSlots;
		// An update's attachments to find again and those that came, and per attachment whether it got another parent.
		std::vector<ECS::Entity> m_Again;
		std::vector<ECS::Entity> m_Came;
		std::vector<std::uint8_t> m_Moved;
		// Attachments FindSteps looks at again, by their place in m_Attached.
		std::vector<std::uint32_t> m_Touched;
		std::vector<std::pair<AssetId, Rig*>> m_Skeletons;
		// The entity index of a character to one past its place in the frame's poses; zero elsewhere.
		std::vector<std::uint32_t> m_PosedOf;
		// Per attachment, how Draw moved it, which Restore then puts back: with its branch, whose worlds are in
		// m_SavedBranches in the order they were written. One the step does not place keeps what is drawn; KeptBranch
		// marks it for DrawBranches.
		static constexpr std::uint8_t NotDrawn = 0, DrawnBranch = 2, KeptBranch = 3;
		std::vector<std::uint8_t> m_Drawn;
		std::vector<std::pair<ECS::Entity, Mat4>> m_SavedBranches;
		// Per attachment, what the renderer draws at its joint (GetHeld).
		std::vector<ECS::Entity> m_HeldEntities;
		std::vector<Mat4> m_HeldJoints;
		std::uint64_t m_HeldRevision = 0;
		// Draw's attachments with branches, and the nodes left to walk.
		std::vector<std::uint32_t> m_Branches;
		std::vector<std::uint32_t> m_Walk;
		// How many attachments the step places.
		std::uint32_t m_Stepping = 0;
		// The colliders FindSteps last looked at: how many, and the tick it closed.
		std::size_t m_Colliders = 0;
		std::uint32_t m_StepsTick = 0;
		// Per character, whether a step before physics poses it.
		std::vector<std::uint8_t> m_Wanted;
		std::vector<StepClip> m_StepClips;
		std::vector<JointPose> m_Scratch;
		// The characters with a request that play a graph, posed in pieces of their own.
		std::vector<std::uint32_t> m_Graphed;
		std::vector<Mat4> m_Joints;
		std::unordered_set<std::uint64_t> m_Reported;
		std::uint64_t m_Step = 0;
	};
}
