// Guards the animation runtime (docs/SkeletalAnimationDesign.md, A2): a clip from another model file binds to a
// character's skeleton by joint name path and samples as its own file's samples do (decided 2026-12-21, (a)); a clip
// that names a missing joint or was made on another rest pose is refused; clip time wraps and holds, crossfades blend,
// and PlayClip starts one. A skinned mesh binds by name path too, stays as stored in the rest pose, and stays inside
// the bounds culling uses through a walk (A3). It also measures T3: decoding and compressing the KayKit clip files at load.

#include "Animation/AnimationClip.hpp"
#include "Animation/Animators.hpp"
#include "Animation/JointView.hpp"
#include "Animation/ModelSkin.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Math/Transform.hpp"
#include "Support/Check.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <span>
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

		// Where one vertex goes with a pose's matrices, as Skinning.comp.hlsl moves it.
		Vec3 Skinned(const ModelMesh& mesh, std::size_t vertex, std::span<const SkinMatrix> matrices)
		{
			const auto& skin = mesh.Skin[vertex];
			const auto& at = mesh.Vertices[vertex].Position;
			std::array<float, 3> moved{};
			for (std::size_t slot = 0; slot < MaxSkinInfluences; ++slot)
				for (std::size_t row = 0; row < 3; ++row)
				{
					const auto& values = matrices[skin.Joints[slot]].Rows[row];
					moved[row] += (values.X * at[0] + values.Y * at[1] + values.Z * at[2] + values.W) * (skin.Weights[slot] / 255.0f);
				}
			return { moved[0], moved[1], moved[2] };
		}

		// How far a point lies outside a box; 0 inside.
		float Outside(Vec3 point, const MeshBounds& box)
		{
			return std::max({ std::abs(point.X - box.Center.X) - box.HalfExtent.X, std::abs(point.Y - box.Center.Y) - box.HalfExtent.Y,
				std::abs(point.Z - box.Center.Z) - box.HalfExtent.Z, 0.0f });
		}

		// One part of a character, worn by a skeleton: in the rest pose it is the stored mesh, and through a walk every
		// skinned vertex stays inside the bounds PoseSkin returns.
		void CheckSkinnedPart(const ModelSkeleton& skeleton, const ModelMesh& mesh, const Mat4& meshToModel,
			const AnimationClip& walk, const ClipBinding& clipBinding, float& rest, float& outside, float& travel)
		{
			const auto skin = MakeModelSkin(mesh);
			const auto binding = BindSkin(skeleton, skin);
			RAVEN_CHECK(binding.has_value());
			if (!binding)
				return;
			for (std::size_t entry = 0; entry < skin.Palette.size(); ++entry)
				RAVEN_CHECK(skeleton.Joints[binding->Targets[entry]].Path == skin.Palette[entry].Path &&
					binding->Targets[entry] == skin.Palette[entry].Joint);
			// Each entry costs a matrix a frame per character, so a part lists only the joints that move it.
			for (const auto& reach : skin.Reach)
				RAVEN_CHECK(reach.HalfExtent.X >= 0.0f);
			// Rigid and uniformly scaled placements only, whose inverse is the transpose over the squared scale.
			Mat4 modelToMesh = Mat4::Identity();
			const float scale2 = meshToModel(0, 0) * meshToModel(0, 0) + meshToModel(1, 0) * meshToModel(1, 0) +
				meshToModel(2, 0) * meshToModel(2, 0);
			for (std::size_t row = 0; row < 3; ++row)
			{
				modelToMesh(row, 3) = 0.0f;
				for (std::size_t column = 0; column < 3; ++column)
				{
					modelToMesh(row, column) = meshToModel(column, row) / scale2;
					modelToMesh(row, 3) -= modelToMesh(row, column) * meshToModel(column, 3);
				}
			}
			std::vector<JointPose> pose(skeleton.Joints.size());
			for (std::size_t joint = 0; joint < pose.size(); ++joint)
				pose[joint] = skeleton.Joints[joint].Rest;
			std::vector<SkinMatrix> matrices(skin.Palette.size());
			PoseSkin(skin, *binding, JointModelMatrices(skeleton, pose), modelToMesh, matrices);
			for (std::size_t vertex = 0; vertex < mesh.Vertices.size(); ++vertex)
			{
				const auto& stored = mesh.Vertices[vertex].Position;
				rest = std::max(rest, Distance(Skinned(mesh, vertex, matrices), { stored[0], stored[1], stored[2] }));
			}
			std::vector<JointPose> scratch(MaxSkeletonJoints);
			for (int step = 0; step <= 12; ++step)
			{
				SampleBound(walk, clipBinding, walk.Compressed.Duration() * static_cast<float>(step) / 12.0f, scratch, pose);
				const auto bounds = PoseSkin(skin, *binding, JointModelMatrices(skeleton, pose), modelToMesh, matrices);
				for (std::size_t vertex = 0; vertex < mesh.Vertices.size(); ++vertex)
				{
					const auto& stored = mesh.Vertices[vertex].Position;
					const auto point = Skinned(mesh, vertex, matrices);
					outside = std::max(outside, Outside(point, bounds));
					travel = std::max(travel, Distance(point, { stored[0], stored[1], stored[2] }));
				}
			}
			// A mesh naming a joint the character lacks is refused, not bound to another.
			auto missing = skeleton;
			missing.Joints[binding->Targets[0]].Path += "_renamed";
			const auto lacking = BindSkin(missing, skin);
			RAVEN_CHECK(!lacking && lacking.error().find("does not have") != std::string::npos);
		}

		// Every skinned part of a character file, and the file decoded whole.
		void CheckSkins(const char* character, const char* clips, const char* clipName)
		{
			const std::filesystem::path path = character;
			const auto bytes = ReadModelBytes(path);
			const auto skeleton = ReadModelSkeleton(bytes, path);
			const auto walk = Clip(clips, clipName);
			const auto clipBinding = BindClip(skeleton, walk);
			RAVEN_CHECK(clipBinding.has_value());
			if (!clipBinding)
				return;
			float rest = 0.0f, outside = 0.0f, travel = 0.0f;
			std::size_t parts = 0;
			const auto nodes = ReadModelNodes(bytes, path);
			std::vector<Mat4> toModel;
			for (const auto& node : nodes)
			{
				const auto local = JointPoseMatrix({ node.Position, node.Rotation, node.Scale });
				toModel.push_back(node.Parent < 0 ? local : toModel[static_cast<std::size_t>(node.Parent)] * local);
				if (!node.Mesh)
					continue;
				const auto mesh = DecodeModelMesh(bytes, path, node.Path);
				if (mesh.Palette.empty())
					continue;
				++parts;
				CheckSkinnedPart(skeleton, mesh, toModel.back(), walk, *clipBinding, rest, outside, travel);
			}
			RAVEN_CHECK(parts != 0);
			CheckSkinnedPart(skeleton, DecodeModelMesh(bytes, path), Mat4::Identity(), walk, *clipBinding, rest, outside, travel);
			std::printf("  %s: %zu skinned parts; rest pose off by %.6f m, %s moves a vertex %.3f m, %.6f m outside its bounds\n",
				character, parts, rest, clipName, travel, outside);
			RAVEN_CHECK(rest < 1.0e-4f);
			RAVEN_CHECK(outside < 1.0e-5f);
			// The walk does move it, or the two checks above would say nothing.
			RAVEN_CHECK(travel > 0.05f);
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

		// A moment in a clip is passed in exactly one step each time round, forward and backward, also at the wrap
		// (docs/CrowdsDesign.md, CR7).
		void CheckClipPassed()
		{
			constexpr float duration = 0.8f;
			for (const bool loop : { true, false })
				for (const float speed : { 1.0f, 2.5f, -1.0f })
					for (const float moment : { 0.01f, 0.37f, 0.795f })
					{
						ECS::AnimatorComponent animator;
						animator.Loop = loop;
						animator.Speed = speed;
						animator.Time = animator.PreviousTime = !loop && speed < 0.0f ? duration : 0.0f;
						int passed = 0, ended = 0;
						// Five times round a looping clip.
						const int steps = static_cast<int>(std::round(5.0f * duration * 60.0f / std::abs(speed)));
						for (int step = 0; step < steps; ++step)
						{
							animator.PreviousTime = animator.Time;
							animator.Time = AdvanceClipTime(animator.Time, speed / 60.0f, duration, loop);
							passed += ClipPassed(animator, moment);
							ended += ClipEnded(animator);
						}
						RAVEN_CHECK(passed == (loop ? 5 : 1));
						RAVEN_CHECK((ended > 0) == !loop);
					}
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
		for (const auto& format : RavenTests::Formats)
			RavenTests::CheckSkins(format.Knight, format.Clips, "Walking_A");
		for (const char* walker : { "Games/Samples/Content/Meshes/Walker.fbx", "Games/Samples/Content/Meshes/Walker.gltf" })
			RavenTests::CheckSkins(walker, walker, "Walk");
		RavenTests::CheckRefusals();
		RavenTests::CheckTime();
		RavenTests::CheckBlend();
		RavenTests::CheckPlayClip();
		RavenTests::CheckClipPassed();
		RavenTests::MeasureLoad();
	});
}
