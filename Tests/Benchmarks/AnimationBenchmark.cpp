// The animation runtime against AN-D's CPU budget (docs/SkeletalAnimationDesign.md, section 8, measurement 1):
// the frame thread's wait while the workers pose 2,000 characters. Run the Release build on the minimum-spec
// laptop from the project's folder and record the output in the design note:
//   out\build\x64-release\RavenEngine\AnimationBenchmark.exe
// Every character is the KayKit Knight playing a clip from the pack's own clip file at its own time; the second
// row has half of them in a crossfade, and the last poses their skins (A3): the palette matrices and bounds of every
// part they wear. Clips are bound beforehand, as they are while a scene runs.

#include "Animation/Animators.hpp"
#include "Animation/JointView.hpp"
#include "Animation/ModelSkin.hpp"
#include "Core/JobSystem.hpp"

#include <algorithm>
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

	std::shared_ptr<const AnimationClip> LoadClip(const char* name)
	{
		const std::filesystem::path path = Clips;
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
		return 0;
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "AnimationBenchmark: %s\n", error.what());
		return 1;
	}
}
