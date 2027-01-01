#include "Animation/GraphStates.hpp"

#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Raven
{
	namespace
	{
		using Graph = AnimationGraph;
		using Component = ECS::AnimationGraphComponent;
		// BlendWeights of one state.
		using Weights = std::array<float, Graph::MaxBlendClips>;

		const Graph::State* FindState(const Graph::Layer& layer, std::uint64_t name) noexcept
		{
			for (const auto& state : layer.States)
				if (state.Name == name)
					return &state;
			return nullptr;
		}

		std::size_t IndexIn(const Graph::Layer& layer, const Graph::State& state) noexcept
		{
			return static_cast<std::size_t>(&state - layer.States.data());
		}

		std::size_t Strongest(const Graph::State& state, std::span<const float> weights) noexcept
		{
			const auto used = weights.first(std::max<std::size_t>(state.Blend.size(), 1));
			return static_cast<std::size_t>(std::ranges::max_element(used) - used.begin());
		}

		// How many times a second a state goes round, its clips in step: the blend of their lengths decides. 0 while
		// none of its clips is loaded.
		float RoundsPerSecond(const GraphClips& graph, const Graph::State& state, const Weights& weights) noexcept
		{
			float length = 0.0f, known = 0.0f;
			for (std::size_t index = 0; index < state.Blend.size(); ++index)
				if (const auto* clip = graph.Clips[state.Blend[index].Clip])
				{
					length += weights[index] * clip->Compressed.Duration();
					known += weights[index];
				}
			return length > 0.0f ? state.Speed * known / length : 0.0f;
		}

		float AdvancePhase(float phase, float rounds, bool loop) noexcept
		{
			const float moved = phase + rounds;
			return loop ? moved - std::floor(moved) : std::clamp(moved, 0.0f, 1.0f);
		}

		// Sends the events of `state`'s `strongest` clip that its phase reached on its way from `from` to `to`.
		void SendEvents(const GraphClips& graph, const Graph::State& state, std::size_t strongest, float from, float to,
			float rounds, GraphStep& result) noexcept
		{
			if (state.Blend.empty())
				return;
			const auto& clip = state.Blend[strongest];
			const auto* played = graph.Clips[clip.Clip];
			if (clip.Events.empty() || !played || !(played->Compressed.Duration() > 0.0f))
				return;
			for (const auto& event : clip.Events)
			{
				const float at = event.Seconds / played->Compressed.Duration();
				const bool reached = rounds >= 1.0f || (to < from ? at > from || at <= to : at > from && at <= to);
				if (reached && at <= 1.0f && result.EventCount < result.Events.size())
					result.Events[result.EventCount++] = event.Name;
			}
		}

		// Before a state's start, for its events at 0.
		constexpr float BeforeStart = -1.0f;

		// Puts the component's parameters in the graph's order, with defaults for those the game has not set.
		GraphNames OrderParameters(const Graph& graph, Component& states) noexcept
		{
			const auto count = graph.Parameters.size();
			bool ordered = count == MaxGraphParameters || states.Names[count] == 0;
			for (std::size_t index = 0; ordered && index < count; ++index)
				ordered = states.Names[index] == graph.Parameters[index].Name;
			if (ordered)
				return GraphNames::Known;
			const auto names = states.Names;
			const auto values = states.Values;
			const auto shown = states.Shown;
			// Before the first step a value the game set shows at once.
			const bool started = states.States[0] != 0;
			states.Names = {};
			states.Values = {};
			states.Shown = {};
			std::size_t kept = 0;
			for (std::size_t index = 0; index < count; ++index)
			{
				const auto& parameter = graph.Parameters[index];
				const auto found = static_cast<std::size_t>(std::ranges::find(names, parameter.Name) - names.begin());
				const bool set = found < names.size();
				kept += set;
				states.Names[index] = parameter.Name;
				states.Values[index] = set ? values[found] : parameter.Default;
				states.Shown[index] = set && started ? shown[found] : states.Values[index];
			}
			const auto given = static_cast<std::size_t>(std::ranges::count_if(names, [](std::uint64_t name) { return name != 0; }));
			return given > kept ? GraphNames::Dropped : GraphNames::Known;
		}

		void StepParameters(const Graph& graph, Component& states, float seconds) noexcept
		{
			for (std::size_t index = 0; index < graph.Parameters.size(); ++index)
			{
				const auto& parameter = graph.Parameters[index];
				auto& shown = states.Shown[index];
				const float value = states.Values[index];
				if (parameter.Kind == Graph::ParameterKind::Number && parameter.Seconds > 0.0f && shown != value)
					shown += (value - shown) * (1.0f - std::exp(-seconds / parameter.Seconds));
				else
					shown = value;
			}
		}

		bool Holds(const Graph::Condition& condition, float value) noexcept
		{
			switch (condition.Is)
			{
			case Graph::Condition::Test::On: return value != 0.0f;
			case Graph::Condition::Test::Off: return value == 0.0f;
			case Graph::Condition::Test::Above: return value > condition.Value;
			case Graph::Condition::Test::Below: return value < condition.Value;
			}
			return false;
		}

		void EndFade(Component& states, std::size_t layer) noexcept
		{
			states.FadeStates[layer] = 0;
			states.FadePhases[layer] = states.FadeElapsed[layer] = states.FadeLengths[layer] = 0.0f;
		}

		// Goes to `to`, fading over `fade` seconds. A fade already under way leaves from whichever of its two states
		// shows more, and one that turns round carries on from where both are, so it does not jump.
		void Enter(Component& states, std::size_t layer, const Graph::State& to, float fade) noexcept
		{
			const float shown = states.FadeStates[layer] == 0 ? 1.0f :
				std::clamp(states.FadeElapsed[layer] / states.FadeLengths[layer], 0.0f, 1.0f);
			if (fade <= 0.0f)
				EndFade(states, layer);
			else if (states.FadeStates[layer] == to.Name)
			{
				const float phase = states.FadePhases[layer];
				states.FadeStates[layer] = std::exchange(states.States[layer], to.Name);
				states.FadePhases[layer] = std::exchange(states.Phases[layer], phase);
				states.FadeLengths[layer] = fade;
				states.FadeElapsed[layer] = (1.0f - shown) * fade;
				// A state that plays once starts again; only its fade carries on.
				if (!to.Loop)
					states.Phases[layer] = states.Elapsed[layer] = 0.0f;
				return;
			}
			else
			{
				if (shown >= 0.5f)
				{
					states.FadeStates[layer] = states.States[layer];
					states.FadePhases[layer] = states.Phases[layer];
				}
				states.FadeElapsed[layer] = 0.0f;
				states.FadeLengths[layer] = fade;
			}
			states.States[layer] = to.Name;
			states.Phases[layer] = states.Elapsed[layer] = 0.0f;
		}

		// Gives which clip shows most of the state the layer ends in.
		std::size_t StepLayer(const GraphClips& graph, Component& states, std::size_t index, float seconds, GraphStep& result) noexcept
		{
			const auto& layer = graph.Graph->Layers[index];
			const auto* state = FindState(layer, states.States[index]);
			std::size_t strongest = 0;
			if (!state)
			{
				// The start, or a state an edit of the graph removed.
				state = &layer.States.front();
				EndFade(states, index);
				states.States[index] = state->Name;
				states.Phases[index] = states.Elapsed[index] = 0.0f;
				strongest = Strongest(*state, BlendWeights(*state, states.Shown));
				SendEvents(graph, *state, strongest, BeforeStart, 0.0f, 0.0f, result);
			}
			else
			{
				const auto weights = BlendWeights(*state, states.Shown);
				strongest = Strongest(*state, weights);
				const float from = states.Phases[index], rounds = seconds * RoundsPerSecond(graph, *state, weights);
				states.Phases[index] = AdvancePhase(from, rounds, state->Loop);
				states.Elapsed[index] += seconds;
				SendEvents(graph, *state, strongest, from, states.Phases[index], state->Loop ? rounds : 0.0f, result);
			}
			if (states.FadeStates[index] != 0)
			{
				const auto* from = FindState(layer, states.FadeStates[index]);
				states.FadeElapsed[index] += seconds;
				if (!from || states.FadeElapsed[index] >= states.FadeLengths[index])
					EndFade(states, index);
				else
					states.FadePhases[index] = AdvancePhase(states.FadePhases[index],
						seconds * RoundsPerSecond(graph, *from, BlendWeights(*from, states.Shown)), from->Loop);
			}
			const auto current = IndexIn(layer, *state);
			for (const auto& transition : layer.Transitions)
			{
				if ((transition.From && *transition.From != current) || transition.To == current ||
					(transition.AtEnd && states.Phases[index] < 1.0f))
					continue;
				if (!std::ranges::all_of(transition.When, [&](const Graph::Condition& condition)
					{ return Holds(condition, states.Values[condition.Parameter]); }))
					continue;
				// The transition takes the triggers it used.
				for (const auto& condition : transition.When)
					if (graph.Graph->Parameters[condition.Parameter].Kind == Graph::ParameterKind::Trigger)
						states.Values[condition.Parameter] = 0.0f;
				const auto& to = layer.States[transition.To];
				Enter(states, index, to, transition.Fade);
				strongest = Strongest(to, BlendWeights(to, states.Shown));
				// A fade that turned round is somewhere along the state, not at its start.
				if (states.Phases[index] == 0.0f)
					SendEvents(graph, to, strongest, BeforeStart, 0.0f, 0.0f, result);
				break;
			}
			return strongest;
		}

		// How the first layer moves the character in the next step of `seconds`, of which `played` pass in its clips. That is
		// worked out ahead, so that the character has moved as far as its clip when the step ends.
		void MoveByClips(const GraphClips& graph, const Component& states, float seconds, float played, GraphStep& result) noexcept
		{
			const auto& layer = graph.Graph->Layers.front();
			const auto add = [&](const Graph::State& state, float phase, float shown)
			{
				// At its end a clip moves nothing, and the character is the game's again.
				if (state.Movement <= 0.0f || (!state.Loop && phase >= 1.0f))
					return;
				result.Share += shown;
				const auto weights = BlendWeights(state, states.Shown);
				const float to = phase + played * RoundsPerSecond(graph, state, weights);
				const float rounds = state.Loop ? std::floor(to) : 0.0f;
				for (std::size_t index = 0; index < state.Blend.size(); ++index)
				{
					const auto* clip = graph.Clips[state.Blend[index].Clip];
					if (!clip || !(weights[index] > 0.0f) || clip->Path.Samples.empty())
						continue;
					const float length = clip->Compressed.Duration();
					auto moved = GroundOffset(*clip, (to - rounds) * length) - GroundOffset(*clip, phase * length);
					if (rounds > 0.0f)
						moved = moved + GroundOffset(*clip, length) * rounds;
					result.Velocity = result.Velocity + moved * (weights[index] * shown * state.Movement / seconds);
				}
			};
			const auto* from = FindState(layer, states.FadeStates[0]);
			const float shown = from ? std::clamp((states.FadeElapsed[0] + played) / states.FadeLengths[0], 0.0f, 1.0f) : 1.0f;
			add(*FindState(layer, states.States[0]), states.Phases[0], shown);
			if (from)
				add(*from, states.FadePhases[0], 1.0f - shown);
		}

		// What a crowd shows of the character.
		void DriveAnimator(const GraphClips& graph, const Component& states, std::size_t strongest,
			ECS::AnimatorComponent& animator) noexcept
		{
			const auto& layer = graph.Graph->Layers.front();
			const auto* state = FindState(layer, states.States[0]);
			const auto clip = state->Blend[strongest].Clip;
			const auto id = graph.Graph->Clips[clip];
			const float time = graph.Clips[clip] ? states.Phases[0] * graph.Clips[clip]->Compressed.Duration() : 0.0f;
			animator.PreviousTime = animator.Clip.Id == id && states.Elapsed[0] > 0.0f ? animator.Time : time;
			animator.Clip.Id = id;
			animator.Time = time;
			animator.Loop = state->Loop;
			animator.InPlace = state->Movement > 0.0f;
			animator.FadeFrom = {};
			animator.FadeFromTime = animator.FadeElapsed = animator.FadeLength = 0.0f;
		}

		// Adds poses up into one by their weights.
		struct Blender
		{
			std::span<JointPose> Sum;
			float Total = 0.0f;

			void Add(std::span<const JointPose> pose, float weight) noexcept
			{
				Total += weight;
				if (Total <= weight)
					std::ranges::copy(pose, Sum.begin());
				else
					BlendPoses(Sum, pose, weight / Total);
			}
		};

		// Moves `pose` by what `to` changes from `from`, both of one joint.
		void AddDifference(JointPose& pose, const JointPose& from, const JointPose& to, float weight) noexcept
		{
			const auto scaled = [weight](float value, float before, float after)
			{
				return std::abs(before) > 1.0e-6f ? value * (1.0f + (after / before - 1.0f) * weight) : value;
			};
			pose.Position = pose.Position + (to.Position - from.Position) * weight;
			pose.Rotation = pose.Rotation * Nlerp(Quat{}, Conjugate(from.Rotation) * to.Rotation, weight);
			pose.Scale = { scaled(pose.Scale.X, from.Scale.X, to.Scale.X), scaled(pose.Scale.Y, from.Scale.Y, to.Scale.Y),
				scaled(pose.Scale.Z, from.Scale.Z, to.Scale.Z) };
		}
	}

	std::array<float, AnimationGraph::MaxBlendClips> BlendWeights(const AnimationGraph::State& state,
		std::span<const float> shown) noexcept
	{
		std::array<float, Graph::MaxBlendClips> weights{};
		const auto count = state.Blend.size();
		if (count == 0)
			return weights;
		if (!state.AlongX)
		{
			weights[0] = 1.0f;
			return weights;
		}
		const float x = shown[*state.AlongX], y = state.AlongY ? shown[*state.AlongY] : 0.0f;
		// Past the outermost clips the outermost shows: a clip's share falls from 1 at its own place to 0 at each other
		// clip's, measured along the line between the two, and the nearest such limit holds.
		float total = 0.0f, nearest = 0.0f;
		std::size_t closest = 0;
		for (std::size_t index = 0; index < count; ++index)
		{
			const auto& own = state.Blend[index];
			const float awayX = x - own.X, awayY = y - own.Y;
			float share = 1.0f;
			for (std::size_t other = 0; other < count; ++other)
				if (other != index)
				{
					const float toX = state.Blend[other].X - own.X, toY = state.Blend[other].Y - own.Y;
					share = std::min(share, 1.0f - (awayX * toX + awayY * toY) / (toX * toX + toY * toY));
				}
			weights[index] = std::max(share, 0.0f);
			total += weights[index];
			if (const float distance = awayX * awayX + awayY * awayY; index == 0 || distance < nearest)
			{
				nearest = distance;
				closest = index;
			}
		}
		if (!(total > 0.0f))
		{
			weights = {};
			weights[closest] = 1.0f;
			return weights;
		}
		for (auto& weight : weights)
			weight /= total;
		return weights;
	}

	GraphStep StepGraph(const GraphClips& graph, ECS::AnimationGraphComponent& states, ECS::AnimatorComponent& animator,
		float seconds) noexcept
	{
		GraphStep result;
		result.Names = OrderParameters(*graph.Graph, states);
		// Hit stops and slow motion stop and slow everything: fades, waits, blends and movement too.
		const float step = seconds;
		seconds *= std::max(animator.Speed, 0.0f);
		StepParameters(*graph.Graph, states, seconds);
		const auto strongest = StepLayer(graph, states, 0, seconds, result);
		for (std::size_t layer = 1; layer < graph.Graph->Layers.size(); ++layer)
			StepLayer(graph, states, layer, seconds, result);
		for (std::size_t index = 0; index < graph.Graph->Parameters.size(); ++index)
		{
			const auto& parameter = graph.Graph->Parameters[index];
			if (parameter.Kind == Graph::ParameterKind::Trigger && states.Values[index] > 0.0f)
				states.Values[index] = parameter.Seconds > seconds ?
					std::max(states.Values[index] - seconds / parameter.Seconds, 0.0f) : 0.0f;
		}
		if (graph.Graph->Moves)
			MoveByClips(graph, states, step, seconds, result);
		DriveAnimator(graph, states, strongest, animator);
		return result;
	}

	std::vector<std::vector<float>> BindMasks(const AnimationGraph& graph, const ModelSkeleton& skeleton,
		std::vector<std::string>& missing)
	{
		std::vector<std::vector<float>> result;
		for (const auto& layer : graph.Layers)
		{
			auto& weights = result.emplace_back();
			if (layer.Masks.empty())
				continue;
			weights.resize(skeleton.Joints.size());
			for (const auto& mask : layer.Masks)
			{
				bool found = false;
				// Parents come first, so a joint follows its parent into the mask.
				std::vector<bool> inside(skeleton.Joints.size());
				for (std::size_t joint = 0; joint < skeleton.Joints.size(); ++joint)
				{
					const bool named = IsNamed(skeleton.Joints[joint], mask.Joint);
					found |= named;
					const auto parent = skeleton.Joints[joint].Parent;
					inside[joint] = named || (parent >= 0 && inside[static_cast<std::size_t>(parent)]);
					if (inside[joint])
						weights[joint] = mask.Weight;
				}
				if (!found)
					missing.push_back(mask.Joint);
			}
		}
		return result;
	}

	void SampleGraph(const GraphClips& graph, const GraphBinding& binding, const ModelSkeleton& skeleton,
		const ECS::AnimationGraphComponent& states, float speed, float lag, std::span<JointPose> scratch,
		std::span<JointPose> poses)
	{
		const auto count = skeleton.Joints.size();
		const auto work = [&](std::size_t index) { return scratch.subspan(index * MaxSkeletonJoints, MaxSkeletonJoints); };
		const auto sampled = work(0), clipPose = work(1).first(count), layerPose = work(2).first(count),
			firstPose = work(3).first(count);
		const auto rest = [&skeleton](std::span<JointPose> target)
		{
			for (std::size_t joint = 0; joint < target.size(); ++joint)
				target[joint] = skeleton.Joints[joint].Rest;
		};
		lag *= std::max(speed, 0.0f);
		rest(poses);
		for (std::size_t index = 0; index < graph.Graph->Layers.size(); ++index)
		{
			const auto& layer = graph.Graph->Layers[index];
			Blender blend{ layerPose }, first{ firstPose };
			const auto add = [&](const Graph::State& state, float phase, float back, float weight)
			{
				const auto weights = BlendWeights(state, states.Shown);
				phase = AdvancePhase(phase, -back * RoundsPerSecond(graph, state, weights), state.Loop);
				for (std::size_t entry = 0; entry < state.Blend.size(); ++entry)
				{
					const auto clip = state.Blend[entry].Clip;
					const float share = weights[entry] * weight;
					if (!(share > 0.0f) || !graph.Clips[clip] || !binding.Clips[clip])
						continue;
					const auto sample = [&](float time, Blender& into)
					{
						rest(clipPose);
						if (clip < binding.Kept.size() && !binding.Kept[clip].Tracks.empty())
							SampleKept(*graph.Clips[clip], *binding.Clips[clip], binding.Kept[clip], time, clipPose);
						else
							SampleBound(*graph.Clips[clip], *binding.Clips[clip], time, sampled, clipPose);
						// The entity itself moves by the clip.
						if (state.Movement > 0.0f)
							HoldInPlace(*graph.Clips[clip], *binding.Clips[clip], time, clipPose);
						into.Add(clipPose, share);
					};
					sample(phase * graph.Clips[clip]->Compressed.Duration(), blend);
					if (layer.Additive)
						sample(0.0f, first);
				}
			};
			// Before its first step a layer shows where it will start.
			const auto* state = FindState(layer, states.States[index]);
			if (!state)
				state = &layer.States.front();
			const auto* from = FindState(layer, states.FadeStates[index]);
			const float shown = from && states.FadeLengths[index] > 0.0f ?
				std::clamp((states.FadeElapsed[index] - lag) / states.FadeLengths[index], 0.0f, 1.0f) : 1.0f;
			// A state is never drawn from before it began.
			add(*state, states.Phases[index], std::min(lag, states.Elapsed[index]), shown);
			if (from)
				add(*from, states.FadePhases[index], lag, 1.0f - shown);
			// What the layer's empty states and missing clips leave shows the layers below; the first has none below.
			if (!(blend.Total > 0.0f))
				continue;
			const float weight = index == 0 ? 1.0f : layer.Weight * std::min(blend.Total, 1.0f);
			const auto& mask = binding.Masks[index];
			for (std::size_t joint = 0; joint < count; ++joint)
			{
				const float own = mask.empty() ? weight : weight * mask[joint];
				if (!(own > 0.0f))
					continue;
				if (layer.Additive)
					AddDifference(poses[joint], firstPose[joint], layerPose[joint], own);
				else if (own >= 1.0f)
					poses[joint] = layerPose[joint];
				else
					BlendPoses(poses.subspan(joint, 1), layerPose.subspan(joint, 1), own);
			}
		}
	}
}
