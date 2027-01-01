// Guards animation graphs (docs/CharactersDesign.md, CH1 to CH4): the
// file's mistakes are refused by line; states change on their conditions, triggers wait and are used once, and fades
// turn round without a jump; a blend's clips share out along one and two parameters; the crowd's clip follows the graph;
// a layer moves only the joints its mask names; events come once on their frames; and a dodge moves the character as far
// as its clip while the pose stays where it is; and what a joint holds goes with it. Over the KayKit Knight and its clips.

#include "Animation/AnimationGraph.hpp"
#include "Animation/Animators.hpp"
#include "Animation/Attachments.hpp"
#include "Animation/GraphStates.hpp"
#include "Animation/JointView.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Support/Check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		constexpr float Step = 1.0f / 60.0f;

		const char* const Knight = "Games/Samples/Content/Meshes/KayKit/Knight.glb";
		const char* const Movement = "Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.glb";
		const char* const Advanced = "Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementAdvanced.glb";
		const char* const General = "Games/Samples/Content/Meshes/KayKit/Rig_Medium_General.glb";

		const char* const Character = R"(raven-animation-graph 1
id 11111111-1111-4111-8111-111111111111
parameter speed 0 smooth 0.1   # how fast it goes
flag airborne
trigger attack wait 0.1

layer Body
state Move
  blend speed
    0.0 clip 00000000-0000-4000-8000-000000000001
    2.0 clip 00000000-0000-4000-8000-000000000002
state Fall
  clip 00000000-0000-4000-8000-000000000003 loop
transition Move -> Fall when airborne fade 0.2
transition Fall -> Move when not airborne fade 0.2

layer Arms mask chest
state Rest
  empty
state Swing
  clip 00000000-0000-4000-8000-000000000004 once
transition Rest -> Swing when attack fade 0.1
transition Swing -> Rest at end fade 0.1
)";

		AnimationGraph Parse(const std::string& text)
		{
			return ParseAnimationGraph(std::as_bytes(std::span(text)), "Test.ravenanim");
		}

		// The error's text; empty when `text` was accepted.
		std::string ErrorOf(const std::string& text)
		{
			try
			{
				Parse(text);
			}
			catch (const std::exception& error)
			{
				return error.what();
			}
			return {};
		}

		void CheckMistakes()
		{
			const std::string head = "raven-animation-graph 1\nid 11111111-1111-4111-8111-111111111111\nparameter speed 0\nlayer Body\n";
			const std::string clip = "  clip 00000000-0000-4000-8000-000000000001";
			const struct { std::string Body; const char* Line; const char* Why; } mistakes[]{
				{ "state A\n" + clip + "\nstate A\n" + clip + "\n", "line 7", "second state" },
				{ "state A\nstate B\n" + clip + "\n", "line 6", "line 5 needs a clip" },
				{ "state A\n  empty\n", "line 6", "first layer" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> C when speed > 1\n", "", "no state \"C\"" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> B\n", "line 9", "when" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> B at end\n", "", "plays once" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> B when sped > 1\n", "line 9", "sped" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> B when speed\n", "line 9", "compare" },
				{ "state A\n  blend speed\n    0 " + clip + "\n", "", "at least two" },
				{ "state A\n  blend speed\n    0 " + clip + "\n    0 " + clip + "\n", "line 8", "one place" },
				{ "state A\n" + clip + " twice\n", "line 6", "twice" },
				{ "state A\n" + clip + "\nlayer Arms\n", "", "needs a state" },
				{ "state A\n  clp x\n", "line 6", "clp" },
				{ "state A\n  event step 0\n" + clip + "\n", "line 6", "clip on the line above" },
				{ "state A\n" + clip + "\nstate B\n" + clip + "\ntransition A -> B when speed > 1\nevent step 0\n", "line 10",
					"clip on the line above" },
				{ "state A\n" + clip + "\n  event step\n", "line 7", "seconds into the clip" },
				{ "state A\n" + clip + " movement far\n", "line 6", "times as far" },
				{ "state A\n" + clip + "\nlayer Arms\nstate B\n" + clip + " movement\n", "line 9", "only the first layer" },
			};
			for (const auto& mistake : mistakes)
			{
				const auto error = ErrorOf(head + mistake.Body);
				const bool found = error.find(mistake.Line) != std::string::npos && error.find(mistake.Why) != std::string::npos;
				if (!found)
					std::fprintf(stderr, "expected \"%s\" and \"%s\" in: %s\n", mistake.Line, mistake.Why, error.c_str());
				RAVEN_CHECK(found);
			}
			RAVEN_CHECK(!ErrorOf("").empty() && !ErrorOf("raven-animation-graph 2\n").empty());
		}

		void CheckBlendWeights()
		{
			AnimationGraph::State state;
			state.AlongX = 0;
			state.Blend = { { 0, 0.0f }, { 0, 1.0f }, { 0, 4.0f } };
			const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-5f; };
			const auto line = [&](float x)
			{
				const float shown[]{ x };
				return BlendWeights(state, shown);
			};
			for (const auto& [x, a, b, c] : { std::array{ -1.0f, 1.0f, 0.0f, 0.0f }, { 0.25f, 0.75f, 0.25f, 0.0f },
				{ 1.0f, 0.0f, 1.0f, 0.0f }, { 2.5f, 0.0f, 0.5f, 0.5f }, { 9.0f, 0.0f, 0.0f, 1.0f } })
			{
				const auto weights = line(x);
				RAVEN_CHECK(near(weights[0], a) && near(weights[1], b) && near(weights[2], c));
			}
			// A middle clip with four around it.
			state.AlongY = 1;
			state.Blend = { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, -1, 0 } };
			for (std::size_t own = 0; own < state.Blend.size(); ++own)
			{
				const float shown[]{ state.Blend[own].X, state.Blend[own].Y };
				RAVEN_CHECK(near(BlendWeights(state, shown)[own], 1.0f));
			}
			for (float x = -2.0f; x <= 2.0f; x += 0.17f)
				for (float y = -2.0f; y <= 2.0f; y += 0.17f)
				{
					const float shown[]{ x, y };
					const auto weights = BlendWeights(state, shown);
					RAVEN_CHECK(near(std::accumulate(weights.begin(), weights.end(), 0.0f), 1.0f));
					RAVEN_CHECK(std::ranges::all_of(weights, [](float weight) { return weight >= 0.0f; }));
				}
		}

		struct Loaded
		{
			AnimationGraph Graph = Parse(Character);
			ModelSkeleton Skeleton;
			std::vector<AnimationClip> Clips;
			GraphClips Play;

			Loaded()
			{
				Skeleton = ReadModelSkeleton(ReadModelBytes(Knight), Knight);
				for (const auto& [file, name] : { std::pair{ General, "Idle_A" }, { Movement, "Walking_A" },
					{ Movement, "Jump_Idle" }, { General, "Throw" } })
				{
					const auto bytes = ReadModelBytes(file);
					Clips.push_back(MakeAnimationClip(ReadModelSkeleton(bytes, file), DecodeModelClip(bytes, file, name)));
				}
				Play.Graph = &Graph;
				for (const auto& clip : Clips)
					Play.Clips.push_back(&clip);
			}
		};

		void CheckStates(const Loaded& loaded)
		{
			ECS::AnimationGraphComponent graph;
			ECS::AnimatorComponent animator;
			const auto step = [&](int count = 1)
			{
				auto names = GraphNames::Known;
				while (count-- > 0)
					names = StepGraph(loaded.Play, graph, animator, Step).Names;
				return names;
			};
			const auto clip = [&](std::size_t index) { return animator.Clip.Id == loaded.Graph.Clips[index]; };
			RAVEN_CHECK(Set(graph, "airborne", false));
			step();
			RAVEN_CHECK(InState(graph, "Move") && InState(graph, "Rest", 1) && clip(0));
			// The blend follows its parameter over `smooth`; the crowd shows the stronger clip.
			Set(graph, "speed", 2.0f);
			step();
			RAVEN_CHECK(graph.Shown[0] > 0.0f && graph.Shown[0] < 1.0f && clip(0));
			step(60);
			RAVEN_CHECK(graph.Shown[0] > 1.99f && clip(1));
			// One second of walking goes as far round as the clip's own length says.
			const float before = graph.Phases[0];
			step(6);
			const float moved = graph.Phases[0] - before;
			RAVEN_CHECK(std::abs((moved < 0.0f ? moved + 1.0f : moved) - 0.1f / loaded.Clips[1].Compressed.Duration()) < 0.01f);

			// A fade that turns round keeps how much of each state shows.
			Set(graph, "airborne", true);
			step(4);
			RAVEN_CHECK(InState(graph, "Fall") && graph.FadeStates[0] == AnimationName("Move").Value && clip(2));
			const float fallShown = graph.FadeElapsed[0] / graph.FadeLengths[0];
			Set(graph, "airborne", false);
			step();
			RAVEN_CHECK(InState(graph, "Move"));
			RAVEN_CHECK(std::abs(graph.FadeElapsed[0] / graph.FadeLengths[0] - (1.0f - fallShown)) < Step / 0.2f + 1.0e-4f);
			step(30);
			RAVEN_CHECK(graph.FadeStates[0] == 0);

			// A trigger is used once, and plays its state to the end.
			RAVEN_CHECK(Fire(graph, "attack"));
			step();
			RAVEN_CHECK(InState(graph, "Swing", 1) && graph.Values[2] == 0.0f && InState(graph, "Move"));
			const int length = static_cast<int>(loaded.Clips[3].Compressed.Duration() / Step);
			step(length - 2);
			RAVEN_CHECK(InState(graph, "Swing", 1));
			// Fired too early, it waits a tenth of a second and passes.
			Fire(graph, "attack");
			graph.Phases[1] = 0.0f;
			step(3);
			RAVEN_CHECK(graph.Values[2] > 0.0f);
			step(6);
			RAVEN_CHECK(graph.Values[2] == 0.0f);
			step(length + 10);
			RAVEN_CHECK(InState(graph, "Rest", 1));

			// Hit stop: nothing moves.
			animator.Speed = 0.0f;
			const auto held = graph.Phases;
			step(5);
			RAVEN_CHECK(graph.Phases == held);
			animator.Speed = 1.0f;
			// A name the graph does not have is dropped, and the others keep their values.
			Set(graph, "sped", 1.0f);
			RAVEN_CHECK(step() == GraphNames::Dropped && step() == GraphNames::Known && graph.Values[0] == 2.0f);
			// A state an edit of the graph removed: the layer starts again.
			graph.States[0] = 12345;
			step();
			RAVEN_CHECK(InState(graph, "Move"));
		}

		float Distance(const JointPose& a, const JointPose& b)
		{
			const float turn = std::abs(a.Rotation.X * b.Rotation.X + a.Rotation.Y * b.Rotation.Y + a.Rotation.Z * b.Rotation.Z +
				a.Rotation.W * b.Rotation.W);
			const auto away = a.Position - b.Position;
			return std::sqrt(Dot(away, away)) + (1.0f - std::min(turn, 1.0f));
		}

		void CheckPose(const Loaded& loaded)
		{
			const auto& skeleton = loaded.Skeleton;
			GraphBinding binding;
			std::vector<std::string> missing;
			binding.Masks = BindMasks(loaded.Graph, skeleton, missing);
			RAVEN_CHECK(missing.empty() && binding.Masks[0].empty() && binding.Masks[1].size() == skeleton.Joints.size());
			const auto inside = std::ranges::count(binding.Masks[1], 1.0f);
			RAVEN_CHECK(inside > 5 && inside < static_cast<std::ptrdiff_t>(skeleton.Joints.size()) - 5);
			std::vector<ClipBinding> bound;
			for (const auto& clip : loaded.Clips)
				bound.push_back(BindClip(skeleton, clip).value());
			for (const auto& clip : bound)
				binding.Clips.push_back(&clip);

			std::vector<JointPose> scratch(GraphScratchPoses * MaxSkeletonJoints), sampled(MaxSkeletonJoints);
			const auto pose = [&](const ECS::AnimationGraphComponent& states, float lag)
			{
				std::vector<JointPose> result(skeleton.Joints.size());
				SampleGraph(loaded.Play, binding, skeleton, states, 1.0f, lag, scratch, result);
				return result;
			};
			const auto clipAt = [&](std::size_t clip, float time)
			{
				std::vector<JointPose> result;
				for (const auto& joint : skeleton.Joints)
					result.push_back(joint.Rest);
				SampleBound(loaded.Clips[clip], bound[clip], time, sampled, result);
				return result;
			};

			ECS::AnimationGraphComponent graph;
			ECS::AnimatorComponent animator;
			Set(graph, "speed", 2.0f);
			StepGraph(loaded.Play, graph, animator, Step);
			for (int step = 0; step < 20; ++step)
				StepGraph(loaded.Play, graph, animator, Step);
			// A walk alone is the walk clip's pose, also between two steps.
			const auto& walk = loaded.Clips[1].Compressed;
			for (const float lag : { 0.0f, 0.5f * Step })
			{
				const auto shown = pose(graph, lag);
				const auto expected = clipAt(1, graph.Phases[0] * walk.Duration() - lag);
				for (std::size_t joint = 0; joint < shown.size(); ++joint)
					RAVEN_CHECK(Distance(shown[joint], expected[joint]) < 1.0e-3f);
			}
			// Swinging: the masked joints are the throw's, the others still walk.
			Fire(graph, "attack");
			for (int step = 0; step < 20; ++step)
				StepGraph(loaded.Play, graph, animator, Step);
			RAVEN_CHECK(InState(graph, "Swing", 1) && graph.FadeStates[1] == 0);
			const auto shown = pose(graph, 0.0f);
			const auto legs = clipAt(1, graph.Phases[0] * walk.Duration());
			const auto arms = clipAt(3, graph.Phases[1] * loaded.Clips[3].Compressed.Duration());
			float differ = 0.0f;
			for (std::size_t joint = 0; joint < shown.size(); ++joint)
			{
				RAVEN_CHECK(Distance(shown[joint], binding.Masks[1][joint] > 0.0f ? arms[joint] : legs[joint]) < 1.0e-3f);
				differ = std::max(differ, Distance(arms[joint], legs[joint]));
			}
			// The two really are different poses.
			RAVEN_CHECK(differ > 0.05f);

			// The chain to a hand holds it where the whole pose does, for the graph and for a clip alone.
			const auto hand = static_cast<std::uint32_t>(std::ranges::find_if(skeleton.Joints,
				[](const ModelJoint& joint) { return IsNamed(joint, "hand.r/handslot.r"); }) - skeleton.Joints.begin());
			RAVEN_CHECK(hand < skeleton.Joints.size());
			const auto chain = MakeJointChain(skeleton, std::span(&hand, 1));
			const auto end = chain.Places[hand];
			RAVEN_CHECK(end + 1u == chain.Skeleton->Joints.size() && chain.Skeleton->Joints.size() < skeleton.Joints.size() / 2);
			GraphBinding onChain;
			std::vector<std::string> beside;
			onChain.Masks = BindMasks(loaded.Graph, *chain.Skeleton, beside);
			std::vector<ClipBinding> chained;
			for (const auto& clip : bound)
				chained.push_back(BindToChain(clip, chain));
			for (const auto& clip : chained)
				onChain.Clips.push_back(&clip);
			PoseRequest request;
			request.Skeleton = &chain.Skeleton;
			request.Graph = &loaded.Play;
			request.GraphOn = &onChain;
			request.States = &graph;
			std::vector<JointPose> work(CharacterScratchPoses);
			std::vector<Mat4> places(chain.Skeleton->Joints.size());
			const auto same = [&](const Mat4& expected)
			{
				PoseCharacter(request, work, places);
				for (std::size_t row = 0; row < 3; ++row)
					for (std::size_t column = 0; column < 4; ++column)
						if (std::abs(places[end](row, column) - expected(row, column)) > 1.0e-4f)
							return false;
				return true;
			};
			RAVEN_CHECK(same(JointModelMatrices(skeleton, shown)[hand]));
			// And from the chain's samples decoded once, as the step plays a graph.
			std::vector<std::vector<std::uint16_t>> tracks(chained.size());
			std::vector<std::vector<JointPose>> frames(chained.size());
			for (std::size_t index = 0; index < chained.size(); ++index)
			{
				const auto& clip = loaded.Clips[index].Compressed;
				for (std::uint16_t track = 0; track < chained[index].Targets.size(); ++track)
					if (chained[index].Targets[track] != ClipBinding::NoTarget)
						tracks[index].push_back(track);
				std::vector<JointPose> decoded(clip.JointCount());
				const auto count = std::max(clip.FrameCount(), 1u);
				for (std::uint32_t frame = 0; frame < count; ++frame)
				{
					clip.Sample(frame + 1 < count ? frame / ClipSampleRate : clip.Duration(), decoded, chained[index].Wanted);
					for (const auto track : tracks[index])
						frames[index].push_back(decoded[track]);
				}
				onChain.Kept.push_back({ tracks[index], frames[index] });
			}
			RAVEN_CHECK(same(JointModelMatrices(skeleton, shown)[hand]));
			onChain.Kept.clear();
			request.Graph = nullptr;
			request.Clip = &loaded.Clips[3];
			request.Binding = &chained[3];
			request.Time = 0.4f;
			RAVEN_CHECK(same(JointModelMatrices(skeleton, clipAt(3, 0.4f))[hand]));
		}

		// An attached entity stands on its joint, live and in the world pass, and its children follow; a joint that moves
		// moves them without any transform changing.
		void CheckAttached()
		{
			ECS::Registry registry;
			Scene scene(registry);
			const auto knight = scene.CreateEntity("knight"), sword = scene.CreateEntity("sword"), tip = scene.CreateEntity("tip");
			ECS::TransformComponent place;
			place.Position = { 10.0f, 0.0f, 0.0f };
			registry.Add(knight, place);
			place.Position = { 0.0f, 0.0f, 0.5f };
			registry.Add(sword, place);
			registry.Add(tip, place);
			scene.SetParent(sword, knight);
			scene.SetParent(tip, sword);
			ECS::JointAttachmentComponent attachment;
			RAVEN_CHECK(SetJoint(attachment, "hand") && GetJoint(attachment) == "hand" &&
				!SetJoint(attachment, std::string(ECS::JointAttachmentComponent::MaxJointName, 'x')));
			registry.Add(sword, attachment);
			// A quarter turn about X lays the sword along -Y.
			ECS::JointPlaceComponent joint;
			joint.Joint = Translation({ 0.0f, 0.0f, 1.0f }) * RotationX(1.57079633f);
			registry.Add(sword, joint);
			const auto at = [&](ECS::Entity entity, Vec3 expected)
			{
				const auto near = [&](const Mat4& world)
				{
					const Vec3 away{ world(0, 3) - expected.X, world(1, 3) - expected.Y, world(2, 3) - expected.Z };
					return Dot(away, away) < 1.0e-8f;
				};
				scene.UpdateWorldTransforms();
				return near(scene.GetWorldTransform(entity)) &&
					near(scene.FindComponent<ECS::WorldTransformComponent>(entity)->World);
			};
			RAVEN_CHECK(at(sword, { 10.0f, -0.5f, 1.0f }) && at(tip, { 10.0f, -1.0f, 1.0f }));
			registry.TryGet<ECS::JointPlaceComponent>(sword)->Joint = Translation({ 0.0f, 0.0f, 2.0f });
			RAVEN_CHECK(at(sword, { 10.0f, 0.0f, 2.5f }) && at(tip, { 10.0f, 0.0f, 3.0f }));
			// Dropped, it is its own again.
			scene.SetParent(sword, {});
			RAVEN_CHECK(at(sword, { 0.0f, 0.0f, 0.5f }));
		}

		// An additive layer adds its clip's change from its first frame: nothing at the start, and over the clip's own
		// first frame the clip itself.
		void CheckAdditive(const Loaded& loaded)
		{
			const auto graph = Parse(R"(raven-animation-graph 1
id 11111111-1111-4111-8111-111111111111
layer Body
state Stand
  clip 00000000-0000-4000-8000-000000000001 speed 0.01
layer Breath additive
state Breathe
  clip 00000000-0000-4000-8000-000000000001
)");
			const auto& skeleton = loaded.Skeleton;
			const auto bound = BindClip(skeleton, loaded.Clips[0]).value();
			GraphClips play{ &graph, { &loaded.Clips[0] } };
			GraphBinding binding{ { &bound }, { {}, {} } };
			std::vector<JointPose> scratch(GraphScratchPoses * MaxSkeletonJoints), sampled(MaxSkeletonJoints);
			std::vector<JointPose> shown(skeleton.Joints.size()), expected(skeleton.Joints.size());
			ECS::AnimationGraphComponent states;
			states.States = { AnimationName("Stand").Value, AnimationName("Breathe").Value };
			for (const float phase : { 0.0f, 0.4f })
			{
				states.Phases = { 0.0f, phase };
				SampleGraph(play, binding, skeleton, states, 1.0f, 0.0f, scratch, shown);
				for (std::size_t joint = 0; joint < expected.size(); ++joint)
					expected[joint] = skeleton.Joints[joint].Rest;
				SampleBound(loaded.Clips[0], bound, phase * loaded.Clips[0].Compressed.Duration(), sampled, expected);
				for (std::size_t joint = 0; joint < shown.size(); ++joint)
					RAVEN_CHECK(Distance(shown[joint], expected[joint]) < 1.0e-3f);
			}
		}

		// Events come once each time their clip reaches them, whatever the step; a state's end and start both count, and a
		// blend sends those of the clip that shows most.
		void CheckEvents(const Loaded& loaded)
		{
			const auto graph = Parse(R"(raven-animation-graph 1
id 11111111-1111-4111-8111-111111111111
parameter speed 0
trigger strike
layer Body
state Move
  blend speed
    0 clip 00000000-0000-4000-8000-000000000001
    1 clip 00000000-0000-4000-8000-000000000002
      event left 0.12
      event right 0.65
state Strike
  clip 00000000-0000-4000-8000-000000000003 once
    event begins 0
    event late 99
transition Move -> Strike when strike
transition Strike -> Move at end
)");
			RAVEN_CHECK(graph.MostEvents == 4 && !graph.Moves);
			const auto& walk = loaded.Clips[1];
			GraphClips play{ &graph, { &loaded.Clips[0], &walk, &loaded.Clips[3] } };
			ECS::AnimationGraphComponent states;
			ECS::AnimatorComponent animator;
			std::vector<std::uint64_t> names;
			const auto run = [&](float seconds, float step)
			{
				names.clear();
				for (int count = static_cast<int>(std::lround(seconds / step)); count > 0; --count)
				{
					const auto result = StepGraph(play, states, animator, step);
					names.insert(names.end(), result.Events.begin(), result.Events.begin() + result.EventCount);
				}
			};
			const auto times = [&](AnimationName name) { return std::ranges::count(names, name.Value); };
			// Standing still, the walk's feet do not sound.
			run(3.0f, Step);
			RAVEN_CHECK(names.empty());
			Set(states, "speed", 1.0f);
			for (const float step : { Step, 1.0f / 30.0f, 0.21f })
			{
				states.Phases[0] = 0.0f;
				run(20.0f * walk.Compressed.Duration(), step);
				RAVEN_CHECK(std::abs(times("left") - 20) <= 1 && std::abs(times("right") - 20) <= 1);
				// In turn, never two of one foot.
				for (std::size_t index = 1; index < names.size(); ++index)
					RAVEN_CHECK(names[index] != names[index - 1]);
			}
			// On the step its time falls in.
			states.Phases[0] = 0.0f;
			run(0.1f, Step);
			RAVEN_CHECK(names.empty());
			run(2.0f * Step, Step);
			RAVEN_CHECK(times("left") == 1);
			Fire(states, "strike");
			run(3.0f, Step);
			RAVEN_CHECK(times("begins") == 1 && times("late") == 0);
			// A hit stop holds its events back too.
			animator.Speed = 0.0f;
			run(2.0f, Step);
			RAVEN_CHECK(names.empty());
		}

		// A dodge moves the character three times as far as its clip, whatever the step, then hands it back to the game; the
		// pose stays over the character's own place.
		void CheckMovement(const Loaded& loaded)
		{
			const auto bytes = ReadModelBytes(Advanced);
			const auto left = MakeAnimationClip(ReadModelSkeleton(bytes, Advanced), DecodeModelClip(bytes, Advanced, "Dodge_Left"));
			const float length = left.Compressed.Duration();
			// The model's left is +X, and the clip goes half a metre.
			const auto whole = GroundOffset(left, length);
			RAVEN_CHECK(std::abs(whole.X - 0.5f) < 0.01f && std::abs(whole.Y) < 0.01f && GroundOffset(left, 0.0f).X == 0.0f);
			RAVEN_CHECK(loaded.Clips[1].Path.Samples.empty() || std::abs(GroundOffset(loaded.Clips[1], 9.0f).X) < 0.01f);

			const auto graph = Parse(R"(raven-animation-graph 1
id 11111111-1111-4111-8111-111111111111
trigger dodge
layer Body
state Stand
  clip 00000000-0000-4000-8000-000000000001
state Dodge
  clip 00000000-0000-4000-8000-000000000002 once movement 3
transition Stand -> Dodge when dodge
)");
			GraphClips play{ &graph, { &loaded.Clips[0], &left } };
			for (const float step : { Step, 0.05f })
			{
				ECS::AnimationGraphComponent states;
				ECS::AnimatorComponent animator;
				RAVEN_CHECK(StepGraph(play, states, animator, step).Share == 0.0f && !animator.InPlace);
				Fire(states, "dodge");
				Vec3 moved{};
				int steps = 0;
				for (auto result = StepGraph(play, states, animator, step); result.Share > 0.0f && steps < 100;
					result = StepGraph(play, states, animator, step), ++steps)
				{
					RAVEN_CHECK(result.Share == 1.0f && animator.InPlace);
					moved = moved + result.Velocity * step;
				}
				RAVEN_CHECK(std::abs(moved.X - 3.0f * whole.X) < 1.0e-3f && std::abs(moved.Y - 3.0f * whole.Y) < 1.0e-3f);
				RAVEN_CHECK(std::abs(static_cast<float>(steps) * step - length) < 1.5f * step);
			}

			const auto& skeleton = loaded.Skeleton;
			const auto bound = BindClip(skeleton, left).value();
			std::vector<JointPose> sampled(MaxSkeletonJoints), pose(skeleton.Joints.size());
			const auto place = [&](float time, bool held)
			{
				for (std::size_t joint = 0; joint < pose.size(); ++joint)
					pose[joint] = skeleton.Joints[joint].Rest;
				SampleBound(left, bound, time, sampled, pose);
				if (held)
					HoldInPlace(left, bound, time, pose);
				return JointModelMatrices(skeleton, pose)[bound.Targets[left.Path.Joint]];
			};
			for (const float time : { 0.0f, 0.13f, 0.27f, length })
			{
				RAVEN_CHECK(std::abs(place(time, true)(0, 3)) < 1.0e-3f && std::abs(place(time, true)(1, 3)) < 1.0e-3f);
				RAVEN_CHECK(std::abs(place(time, false)(0, 3) - GroundOffset(left, time).X) < 1.0e-3f);
			}
			// A crowd's pose, which has no graph, stays too.
			const auto shared = std::make_shared<const ModelSkeleton>(skeleton);
			PoseRequest request;
			request.Skeleton = &shared;
			request.Clip = &left;
			request.Binding = &bound;
			request.Time = length;
			request.InPlace = true;
			PoseStore store;
			store.Pose(std::span(&request, 1), nullptr);
			RAVEN_CHECK(std::abs(store.GetPosed()[0].Joints[bound.Targets[left.Path.Joint]](0, 3)) < 1.0e-3f);
		}
	}
}

int main()
{
	return RavenTests::Run("AnimationGraphTests", []
	{
		RavenTests::CheckMistakes();
		RavenTests::CheckBlendWeights();
		const RavenTests::Loaded loaded;
		RavenTests::CheckStates(loaded);
		RavenTests::CheckPose(loaded);
		RavenTests::CheckAdditive(loaded);
		RavenTests::CheckEvents(loaded);
		RavenTests::CheckMovement(loaded);
		RavenTests::CheckAttached();
	});
}
