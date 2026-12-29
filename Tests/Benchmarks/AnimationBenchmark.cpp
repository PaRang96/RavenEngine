// The animation runtime against AN-D's CPU budget (docs/SkeletalAnimationDesign.md, section 8, measurement 1):
// the frame thread's wait while the workers pose 2,000 characters. Run the Release build on the minimum-spec
// laptop from the project's folder and record the output in the design note:
//   out\build\x64-release\RavenEngine\AnimationBenchmark.exe
// Every character is the KayKit Knight playing a clip from the pack's own clip file at its own time; the second
// row has half of them in a crossfade, and the last poses their skins (A3): the palette matrices and bounds of every
// part they wear. Clips are bound beforehand, as they are while a scene runs.
//
// The last rows are animation graphs (docs/CharactersDesign.md, section 6): the rules of 5,000 units on the fixed step,
// and the poses of 50 heroes with every layer of the sample Knight's graph in a fade, the most it ever samples.

#include "Animation/AnimationGraph.hpp"
#include "Animation/Animators.hpp"
#include "Animation/GraphStates.hpp"
#include "Animation/JointView.hpp"
#include "Animation/ModelSkin.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/Model.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace
{
	using namespace Raven;

	constexpr const char* Character = "Games/Samples/Content/Meshes/KayKit/Knight.glb";
	constexpr const char* Clips = "Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.glb";
	constexpr std::uint32_t Characters = 2000;
	constexpr int Frames = 600;

	std::shared_ptr<const AnimationClip> LoadClip(const char* name, const char* file = Clips)
	{
		const std::filesystem::path path = file;
		const auto bytes = ReadModelBytes(path);
		return std::make_shared<const AnimationClip>(MakeAnimationClip(ReadModelSkeleton(bytes, path),
			DecodeModelClip(bytes, path, name)));
	}

	void Print(const char* label, std::vector<double>& times)
	{
		std::sort(times.begin(), times.end());
		std::printf("%-44s median %.3f ms, p95 %.3f ms, max %.3f ms\n", label, times[times.size() / 2],
			times[times.size() * 95 / 100], times.back());
	}

	// PoseSkin for every part of every character, split among the workers as SkinnedMeshes splits it.
	void MeasureSkins(const char* label, const ModelSkeleton& skeleton, JobSystem& workers)
	{
		const std::filesystem::path path = Character;
		const auto bytes = ReadModelBytes(path);
		std::vector<ModelSkin> skins;
		std::vector<SkinBinding> bindings;
		std::vector<std::size_t> offsets;
		std::size_t matrices = 0;
		for (const auto& node : ReadModelNodes(bytes, path))
			if (const auto mesh = node.Mesh ? DecodeModelMesh(bytes, path, node.Path) : ModelMesh{}; !mesh.Palette.empty())
			{
				skins.push_back(MakeModelSkin(mesh));
				bindings.push_back(BindSkin(skeleton, skins.back()).value());
				offsets.push_back(matrices);
				matrices += skins.back().Palette.size();
			}
		std::vector<JointPose> rest;
		for (const auto& joint : skeleton.Joints)
			rest.push_back(joint.Rest);
		const auto joints = JointModelMatrices(skeleton, rest);
		std::vector<SkinMatrix> palette(matrices * Characters);
		std::vector<MeshBounds> bounds(skins.size() * Characters);
		const auto runs = (workers.GetWorkerCount() + 1) * 4;
		std::vector<double> times;
		times.reserve(Frames);
		for (int frame = 0; frame < Frames; ++frame)
		{
			const auto start = std::chrono::steady_clock::now();
			workers.ParallelFor(runs, [&](std::uint32_t run) noexcept
			{
				for (auto index = Characters * run / runs; index < Characters * (run + 1) / runs; ++index)
					for (std::size_t part = 0; part < skins.size(); ++part)
						bounds[index * skins.size() + part] = PoseSkin(skins[part], bindings[part], joints, Mat4::Identity(),
							std::span(palette).subspan(index * matrices + offsets[part], skins[part].Palette.size()));
			});
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		std::printf("%zu skinned parts and %zu palette matrices a character\n", skins.size(), matrices);
		Print(label, times);
	}

	// The sample Knight's graph with its clips, which come from several files.
	struct KnightGraph
	{
		static constexpr const char* Path = "Games/Samples/Content/Animation/Knight.ravenanim";
		static constexpr const char* Files[]{ Clips, "Games/Samples/Content/Meshes/KayKit/Rig_Medium_General.glb",
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementAdvanced.glb",
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_CombatMelee.glb" };

		AnimationGraph Graph = ParseAnimationGraph(ReadModelBytes(Path), Path);
		std::vector<std::shared_ptr<const AnimationClip>> Held;
		GraphClips Play;

		KnightGraph()
		{
			Play.Graph = &Graph;
			Held.resize(Graph.Clips.size());
			for (const char* file : Files)
				for (const auto& clip : ReadModel(file).Clips)
					if (const auto found = std::ranges::find(Graph.Clips, clip.Id); found != Graph.Clips.end())
						Held[static_cast<std::size_t>(found - Graph.Clips.begin())] = LoadClip(clip.Name.c_str(), file);
			for (const auto& clip : Held)
			{
				if (!clip)
					throw std::runtime_error("A clip of the Knight's graph is in none of the files");
				Play.Clips.push_back(clip.get());
			}
		}
	};

	// StepGraph for every unit, gathered and split among the workers as StepAnimators does it.
	void MeasureRules(const KnightGraph& knight, JobSystem& workers)
	{
		constexpr std::uint32_t Units = 5000, Chunk = 128;
		ECS::Registry registry;
		for (std::uint32_t unit = 0; unit < Units; ++unit)
		{
			const auto entity = registry.Create();
			registry.Add(entity, ECS::AnimatorComponent{});
			registry.Add(entity, ECS::AnimationGraphComponent{});
			registry.Add(entity, ECS::MoverComponent{});
			registry.Add(entity, ECS::TransformComponent{});
		}
		struct Unit
		{
			ECS::AnimationGraphComponent* States;
			ECS::AnimatorComponent* Animator;
			ECS::Entity Entity;
		};
		std::vector<Unit> units;
		std::atomic<std::uint64_t> events = 0;
		std::vector<double> times;
		for (int frame = 0; frame < Frames; ++frame)
		{
			std::uint32_t unit = 0;
			registry.View<ECS::AnimationGraphComponent>().Each([&](ECS::Entity, ECS::AnimationGraphComponent& graph)
			{
				// Each changes its speed, is hit, swings and dodges about once a second, as in a fight.
				const auto turn = (static_cast<std::uint32_t>(frame) + unit * 7) % 60;
				if (turn == 0)
					Set(graph, "speed", static_cast<float>((static_cast<std::uint32_t>(frame) + unit) % 5));
				if (turn == 20)
					Fire(graph, "attack");
				if (turn == 40)
					Fire(graph, "hit");
				if (turn == 50)
					Fire(graph, "dodge");
				++unit;
			});
			const auto start = std::chrono::steady_clock::now();
			units.clear();
			registry.View<ECS::AnimationGraphComponent, ECS::AnimatorComponent>().Each(
				[&](ECS::Entity entity, ECS::AnimationGraphComponent& graph, ECS::AnimatorComponent& animator)
				{ units.push_back({ &graph, &animator, entity }); });
			workers.ParallelFor((Units + Chunk - 1) / Chunk, [&](std::uint32_t chunk) noexcept
			{
				std::uint64_t sent = 0;
				for (auto index = chunk * Chunk; index < std::min(Units, (chunk + 1) * Chunk); ++index)
				{
					const auto result = StepGraph(knight.Play, *units[index].States, *units[index].Animator, 1.0f / 60.0f);
					sent += result.EventCount;
					if (result.Share > 0.0f)
						registry.TryGet<ECS::MoverComponent>(units[index].Entity)->ClipVelocity = result.Velocity *
							registry.TryGet<const ECS::TransformComponent>(units[index].Entity)->Scale.X;
				}
				events.fetch_add(sent, std::memory_order_relaxed);
			});
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		Print("graph rules of 5,000 units, on the workers", times);
		std::printf("%.0f events a step\n", static_cast<double>(events) / Frames);
	}

	void Measure(const char* label, PoseStore& store, std::vector<PoseRequest> requests, JobSystem* workers)
	{
		std::vector<double> times;
		times.reserve(Frames);
		for (int frame = 0; frame < Frames; ++frame)
		{
			for (auto& request : requests)
			{
				request.Time = AdvanceClipTime(request.Time, 1.0f / 60.0f, request.Clip->Compressed.Duration(), true);
				if (request.FadeFrom)
					request.FadeTime = AdvanceClipTime(request.FadeTime, 1.0f / 60.0f,
						request.FadeFrom->Compressed.Duration(), true);
			}
			const auto start = std::chrono::steady_clock::now();
			store.Pose(requests, workers);
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		Print(label, times);
	}
}

int main()
{
	try
	{
		const std::filesystem::path path = Character;
		const auto skeleton = std::make_shared<const ModelSkeleton>(ReadModelSkeleton(ReadModelBytes(path), path));
		const auto walk = LoadClip("Walking_A");
		const auto run = LoadClip("Running_A");
		PoseStore store;
		const auto* walkBinding = store.Bind(skeleton, walk);
		const auto* runBinding = store.Bind(skeleton, run);
		if (!walkBinding || !runBinding)
			throw std::runtime_error("the clips do not play on the character");
		std::vector<PoseRequest> plain;
		for (std::uint32_t index = 0; index < Characters; ++index)
		{
			PoseRequest request;
			request.Skeleton = &skeleton;
			request.Clip = walk.get();
			request.Binding = walkBinding;
			request.Time = AdvanceClipTime(0.0f, static_cast<float>(index) * 0.137f, walk->Compressed.Duration(), true);
			plain.push_back(request);
		}
		auto fading = plain;
		for (std::size_t index = 0; index < fading.size(); index += 2)
		{
			fading[index].FadeFrom = run.get();
			fading[index].FadeBinding = runBinding;
			fading[index].Weight = 0.5f;
		}
		JobSystem workers;
		std::printf("%u characters of %zu joints, %u workers and the frame thread\n", Characters,
			skeleton->Joints.size(), workers.GetWorkerCount());
		Measure("one clip each, on the workers", store, plain, &workers);
		Measure("half in a crossfade, on the workers", store, fading, &workers);
		Measure("one clip each, on one thread", store, plain, nullptr);
		MeasureSkins("skins of every part, on the workers", *skeleton, workers);

		const KnightGraph knight;
		MeasureRules(knight, workers);
		constexpr std::uint32_t Heroes = 50;
		std::vector<std::string> missing;
		GraphBinding on{ {}, BindMasks(knight.Graph, *skeleton, missing) };
		for (const auto& clip : knight.Held)
			on.Clips.push_back(store.Bind(skeleton, clip));
		std::vector<ECS::AnimationGraphComponent> states(Heroes);
		std::vector<PoseRequest> requests;
		for (std::uint32_t hero = 0; hero < Heroes; ++hero)
		{
			auto& state = states[hero];
			ECS::AnimatorComponent animator;
			const auto step = [&] { StepGraph(knight.Play, state, animator, 1.0f / 60.0f); };
			Set(state, "speed", 0.8f + 0.05f * static_cast<float>(hero));
			for (std::uint32_t warm = 0; warm < 30 + hero; ++warm)
				step();
			// Left halfway into a fall, a swing and a hit.
			Set(state, "airborne", true);
			Fire(state, "attack");
			Fire(state, "hit");
			step();
			step();
			PoseRequest request;
			request.Skeleton = &skeleton;
			request.Graph = &knight.Play;
			request.GraphOn = &on;
			request.States = &state;
			requests.push_back(request);
		}
		std::vector<double> times;
		for (int frame = 0; frame < Frames; ++frame)
		{
			const auto start = std::chrono::steady_clock::now();
			store.Pose(requests, &workers);
			times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}
		Print("poses of 50 heroes, every layer in a fade", times);
		return 0;
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "AnimationBenchmark: %s\n", error.what());
		return 1;
	}
}
