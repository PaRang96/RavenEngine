// Guards the animation runtime (docs/SkeletalAnimationDesign.md, A2): a clip from another model file binds to a
// character's skeleton by joint name path and samples as its own file's samples do (decided 2026-12-21, (a)); a clip
// that names a missing joint or was made on another rest pose is refused; clip time wraps and holds, crossfades blend,
// and PlayClip starts one. It also measures T3: decoding and compressing the KayKit clip files at load.

#include "Animation/AnimationClip.hpp"
#include "Animation/Animators.hpp"
#include "Animation/JointView.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Math/Transform.hpp"
#include "Support/Check.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		struct Format
		{
			const char* Knight;
			const char* Clips;
		};
		const Format Formats[] = {
			{ "Games/Samples/Content/Meshes/KayKit/Knight.fbx",
				"Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.fbx" },
			{ "Games/Samples/Content/Meshes/KayKit/Knight.glb",
				"Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.glb" },
		};
		const char* const ClipFiles[] = {
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_General.fbx",
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.fbx",
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_General.glb",
			"Games/Samples/Content/Meshes/KayKit/Rig_Medium_MovementBasic.glb",
		};

		ModelSkeleton Skeleton(const char* file)
		{
			const std::filesystem::path path = file;
			return ReadModelSkeleton(ReadModelBytes(path), path);
		}

		AnimationClip Clip(const char* file, const char* name)
		{
			const std::filesystem::path path = file;
			const auto bytes = ReadModelBytes(path);
			return MakeAnimationClip(ReadModelSkeleton(bytes, path), DecodeModelClip(bytes, path, name));
		}

		float Distance(Vec3 a, Vec3 b)
		{
			return std::sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z));
		}

		Vec3 Origin(const Mat4& matrix)
		{
			const auto point = matrix * Vec4{ 0.0f, 0.0f, 0.0f, 1.0f };
			return { point.X, point.Y, point.Z };
		}

		// The clip file's walk on the Knight: each joint the binding moves sits where it sits on the clip file's own
		// skeleton, in model space, at frames and between them.
		void CheckBoundWalk(const Format& format)
		{
			const auto knight = Skeleton(format.Knight);
			const auto own = Skeleton(format.Clips);
			const auto clip = Clip(format.Clips, "Walking_A");
			const auto binding = BindClip(knight, clip);
			RAVEN_CHECK(binding.has_value());
			if (!binding)
			{
				std::printf("  %s: %s\n", format.Knight, binding.error().c_str());
				return;
			}
			RAVEN_CHECK(binding->Targets.size() == clip.Joints.size());
			for (std::size_t joint = 0; joint < clip.Joints.size(); ++joint)
				RAVEN_CHECK(knight.Joints[binding->Targets[joint]].Path == clip.Joints[joint]);
			std::vector<JointPose> scratch(MaxSkeletonJoints);
			float largest = 0.0f;
			for (const float time : { 0.0f, 0.2f, 0.5f, 0.517f, clip.Compressed.Duration() })
			{
				std::vector<JointPose> onKnight(knight.Joints.size());
				for (std::size_t joint = 0; joint < knight.Joints.size(); ++joint)
					onKnight[joint] = knight.Joints[joint].Rest;
				SampleBound(clip, *binding, time, scratch, onKnight);
				std::vector<JointPose> onOwn(own.Joints.size());
				clip.Compressed.Sample(time, onOwn);
				const auto knightMatrices = JointModelMatrices(knight, onKnight);
				const auto ownMatrices = JointModelMatrices(own, onOwn);
				for (std::size_t joint = 0; joint < clip.Joints.size(); ++joint)
					largest = std::max(largest,
						Distance(Origin(knightMatrices[binding->Targets[joint]]), Origin(ownMatrices[joint])));
			}
			std::printf("  %s: Walking_A on the Knight, %zu joints bound, largest gap %.6f m\n", format.Knight,
				binding->Targets.size(), largest);
			RAVEN_CHECK(largest < 1.0e-5f);
		}

		void CheckRefusals()
		{
			const auto knight = Skeleton(Formats[1].Knight);
			const auto clip = Clip(Formats[1].Clips, "Walking_A");
			// A joint the skeleton lacks.
			auto missing = knight;
			missing.Joints.back().Path += "_renamed";
			const auto lacking = BindClip(missing, clip);
			RAVEN_CHECK(!lacking.has_value());
			RAVEN_CHECK(!lacking && lacking.error().find("does not have") != std::string::npos);
			// Another rest pose: one joint moved a centimetre.
			auto moved = knight;
			moved.Joints.back().Rest.Position.X += 0.01f;
			const auto rest = BindClip(moved, clip);
			RAVEN_CHECK(!rest.has_value());
			RAVEN_CHECK(!rest && rest.error().find("rest pose") != std::string::npos);
			// Within the tolerance it still binds.
			auto rounded = knight;
			rounded.Joints.back().Rest.Position.X += 0.5f * RestPositionTolerance;
			RAVEN_CHECK(BindClip(rounded, clip).has_value());
			// FBX and glTF split the hips' rest pose differently (A1), so a clip of one format refuses the other's Knight.
			const auto across = BindClip(Skeleton(Formats[0].Knight), clip);
			std::printf("  glTF clip on the FBX Knight: %s\n", across ? "bound" : across.error().c_str());
		}

		void CheckTime()
		{
			const auto near = [](float value, float expected) { return std::abs(value - expected) < 1.0e-5f; };
			RAVEN_CHECK(near(AdvanceClipTime(0.9f, 0.2f, 1.0f, true), 0.1f));
			RAVEN_CHECK(near(AdvanceClipTime(0.1f, -0.2f, 1.0f, true), 0.9f));
			RAVEN_CHECK(AdvanceClipTime(0.9f, 0.2f, 1.0f, false) == 1.0f);
			RAVEN_CHECK(AdvanceClipTime(0.1f, -0.2f, 1.0f, false) == 0.0f);
			RAVEN_CHECK(AdvanceClipTime(0.5f, 0.2f, 0.0f, true) == 0.0f);
			RAVEN_CHECK(near(AdvanceClipTime(0.25f, 3.0f, 1.0f, true), 0.25f));
		}

		void CheckBlend()
		{
			const Quat quarter = QuatFromAxisAngle({ 0.0f, 0.0f, 1.0f }, 1.5707964f);
			// The same rotation stored with its sign flipped still blends along the shorter arc.
			const Quat flipped{ -quarter.X, -quarter.Y, -quarter.Z, -quarter.W };
			for (const auto& target : { quarter, flipped })
			{
				std::vector<JointPose> from(1);
				const std::vector<JointPose> to{ { { 2.0f, 0.0f, 0.0f }, target, { 3.0f, 3.0f, 3.0f } } };
				BlendPoses(from, to, 0.5f);
				RAVEN_CHECK(Distance(from[0].Position, { 1.0f, 0.0f, 0.0f }) < 1.0e-6f);
				RAVEN_CHECK(Distance(from[0].Scale, { 2.0f, 2.0f, 2.0f }) < 1.0e-6f);
				const Vec3 turned = Rotate(from[0].Rotation, { 1.0f, 0.0f, 0.0f });
				RAVEN_CHECK(Distance(turned, { 0.70710678f, 0.70710678f, 0.0f }) < 1.0e-5f);
			}
			std::vector<JointPose> kept(1);
			const std::vector<JointPose> to{ { { 2.0f, 0.0f, 0.0f }, quarter, { 1.0f, 1.0f, 1.0f } } };
			BlendPoses(kept, to, 0.0f);
			RAVEN_CHECK(Distance(kept[0].Position, {}) < 1.0e-7f);
			BlendPoses(kept, to, 1.0f);
			RAVEN_CHECK(Distance(kept[0].Position, { 2.0f, 0.0f, 0.0f }) < 1.0e-7f);
		}

		void CheckPlayClip()
		{
			ECS::AnimatorComponent animator;
			AssetRef<AnimationAsset> walk;
			walk.Id = AssetId::Parse("ab076bbc-06d7-4d32-9e2a-4501df46734a");
			AssetRef<AnimationAsset> run;
			run.Id = AssetId::Parse("8fea9277-c337-49b9-90d3-e8811d7509e0");
			// From the rest pose: no fade, whatever was asked.
			PlayClip(animator, walk, 0.3f);
			RAVEN_CHECK(animator.Clip.Id == walk.Id && !animator.FadeFrom.Id.IsValid() && animator.FadeLength == 0.0f);
			animator.Time = 0.4f;
			PlayClip(animator, run, 0.3f);
			RAVEN_CHECK(animator.Clip.Id == run.Id && animator.Time == 0.0f);
			RAVEN_CHECK(animator.FadeFrom.Id == walk.Id && animator.FadeFromTime == 0.4f && animator.FadeLength == 0.3f &&
				animator.FadeElapsed == 0.0f);
			PlayClip(animator, walk);
			RAVEN_CHECK(animator.Clip.Id == walk.Id && !animator.FadeFrom.Id.IsValid());
		}

		// T3: what compressing at load costs, for every clip of the KayKit clip files. Printed, not checked; the A2
		// record keeps the numbers.
		void MeasureLoad()
		{
			using Clock = std::chrono::steady_clock;
			for (const char* file : ClipFiles)
			{
				const std::filesystem::path path = file;
				const auto bytes = ReadModelBytes(path);
				const auto skeleton = ReadModelSkeleton(bytes, path);
				double decode = 0.0, compress = 0.0, slowest = 0.0;
				std::string slowestName;
				std::size_t raw = 0, packed = 0, count = 0;
				for (const auto& name : ListModelClips(bytes, path))
				{
					const auto start = Clock::now();
					const auto clip = DecodeModelClip(bytes, path, name);
					const auto decoded = Clock::now();
					const auto made = MakeAnimationClip(skeleton, clip);
					const auto end = Clock::now();
					decode += std::chrono::duration<double, std::milli>(decoded - start).count();
					const double took = std::chrono::duration<double, std::milli>(end - decoded).count();
					compress += took;
					if (took > slowest)
					{
						slowest = took;
						slowestName = name + " (" + std::to_string(clip.FrameCount) + " frames)";
					}
					raw += clip.Poses.size() * sizeof(JointPose);
					packed += made.Compressed.ByteSize();
					++count;
				}
				std::printf("  %s: %zu clips, decode %.1f ms, compress %.1f ms (slowest %s, %.1f ms), %zu -> %zu bytes\n",
					file, count, decode, compress, slowestName.c_str(), slowest, raw, packed);
			}
		}
	}
}

int main()
{
	return RavenTests::Run("AnimationRuntimeTests", []
	{
		for (const auto& format : RavenTests::Formats)
			RavenTests::CheckBoundWalk(format);
		RavenTests::CheckRefusals();
		RavenTests::CheckTime();
		RavenTests::CheckBlend();
		RavenTests::CheckPlayClip();
		RavenTests::MeasureLoad();
	});
}
