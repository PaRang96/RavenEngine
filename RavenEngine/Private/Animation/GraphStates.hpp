#pragma once

#include "Animation/AnimationClip.hpp"
#include "Animation/AnimationGraph.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Core/Api.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	namespace ECS
	{
		struct AnimatorComponent;
	}

	// What an animation graph's character does (docs/CharactersDesign.md): StepGraph moves its states on the fixed step
	// and SampleGraph blends its pose for a frame. Neither allocates or writes anything shared, so the workers run both.

	// A graph with the clips a scene holds for it, in the order of AnimationGraph::Clips; null for one not loaded, which
	// plays as nothing. Borrowed from the scene's leases.
	struct GraphClips
	{
		const AnimationGraph* Graph = nullptr;
		std::vector<const AnimationClip*> Clips;
	};

	enum class GraphNames : std::uint8_t
	{
		Known,
		// Code set a parameter the graph does not have; it was dropped.
		Dropped,
	};

	// What one step gives beside the components it changes.
	struct GraphStep
	{
		// AnimationGraph::MostEvents never passes it.
		static constexpr std::size_t MaxEvents = MaxGraphLayers * 2 * AnimationGraph::MaxClipEvents;

		GraphNames Names = GraphNames::Known;
		// How fast the first layer's states move the character over the ground in the next step, in its own space, and how
		// much of its movement they decide, 0 to 1 (`movement`).
		Vec3 Velocity{};
		float Share = 0.0f;
		std::uint32_t EventCount = 0;
		// The first EventCount are the names of this step's events, by layer and then as the file lists them.
		std::array<std::uint64_t, MaxEvents> Events;
	};

	// One fixed step of `seconds`: parameters, times, transitions, then what `animator` plays for a crowd, which is the
	// strongest clip of the first layer's state. Events come from the clip that shows most of the state a layer is in,
	// not of one it is leaving.
	RAVEN_API GraphStep StepGraph(const GraphClips& graph, ECS::AnimationGraphComponent& states, ECS::AnimatorComponent& animator,
		float seconds) noexcept;

	// How much of each of a state's clips shows, adding up to 1, at the parameters `shown`. Along one parameter that is
	// the share between the two clips on either side; along two, each clip gives way toward every other one.
	RAVEN_API std::array<float, AnimationGraph::MaxBlendClips> BlendWeights(const AnimationGraph::State& state,
		std::span<const float> shown) noexcept;

	// A graph's clips and masks on one skeleton.
	struct GraphBinding
	{
		// In the order of AnimationGraph::Clips; null for one that is not loaded or was refused.
		std::vector<const ClipBinding*> Clips;
		// Each layer's weight per joint; empty for a layer without a mask.
		std::vector<std::vector<float>> Masks;
		// Beside Clips, or empty: per clip, the samples of the tracks a pose needs, already decoded. A clip with any plays
		// from them instead of decoding (Attachments' step, which poses only the chain).
		std::vector<KeptSamples> Kept;
	};

	// Each layer's masks on `skeleton`. Joints no mask names stay with the layers below; `missing` collects the masks
	// that name no joint.
	RAVEN_API std::vector<std::vector<float>> BindMasks(const AnimationGraph& graph, const ModelSkeleton& skeleton,
		std::vector<std::string>& missing);

	// Joint poses SampleGraph works in, beside the pose it writes.
	inline constexpr std::size_t GraphScratchPoses = 4;

	// The pose `lag` seconds before the last step, over the rest pose of `skeleton`, into `poses`, one per joint;
	// `scratch` holds GraphScratchPoses * MaxSkeletonJoints.
	RAVEN_API void SampleGraph(const GraphClips& graph, const GraphBinding& binding, const ModelSkeleton& skeleton,
		const ECS::AnimationGraphComponent& states, float speed, float lag, std::span<JointPose> scratch,
		std::span<JointPose> poses);
}
