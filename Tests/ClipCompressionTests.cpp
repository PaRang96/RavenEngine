// Guards clip compression (docs/SkeletalAnimationDesign.md, AN-C (c) and A2): ACL keeps the walker test character's clips
// within its precision at every frame and between frames, Raven's shorter last frame maps onto ACL's even frames, and a
// clip that does not fit its skeleton is refused.

#include "Animation/CompressedClip.hpp"
#include "Animation/JointView.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Math/Transform.hpp"
#include "Support/Check.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		// ACL keeps points ClipShellDistance from each joint within ClipPrecision; the check allows float rounding in
		// Raven's own matrix products on top.
		constexpr float Tolerance = 2.0f * CompressedClip::ClipPrecision;

		const char* const Files[] = { "Games/Samples/Content/Meshes/Walker.fbx", "Games/Samples/Content/Meshes/Walker.gltf" };

		Vec3 Apply(const Mat4& matrix, Vec3 point)
		{
			const auto result = matrix * Vec4{ point.X, point.Y, point.Z, 1.0f };
			return { result.X, result.Y, result.Z };
		}

		float Distance(Vec3 a, Vec3 b)
		{
			return std::sqrt((a.X - b.X) * (a.X - b.X) + (a.Y - b.Y) * (a.Y - b.Y) + (a.Z - b.Z) * (a.Z - b.Z));
		}

		// The largest distance between the two poses' joints and the points ACL measures around them, in model space.
		float PoseError(const ModelSkeleton& skeleton, std::span<const JointPose> expected, std::span<const JointPose> actual)
		{
			const auto a = JointModelMatrices(skeleton, expected);
			const auto b = JointModelMatrices(skeleton, actual);
			constexpr float d = CompressedClip::ClipShellDistance;
			const Vec3 points[] = { { 0, 0, 0 }, { d, 0, 0 }, { 0, d, 0 }, { 0, 0, d } };
			float error = 0.0f;
			for (std::size_t joint = 0; joint < a.size(); ++joint)
			{
				for (const auto point : points)
					error = std::max(error, Distance(Apply(a[joint], point), Apply(b[joint], point)));
			}
			return error;
		}

		// The raw clip between its frames f and f + 1, a fraction t of the way: positions and scales lerped, rotations
		// nlerped along the shorter arc, as ACL interpolates.
		std::vector<JointPose> RawBetween(const ModelClip& clip, std::size_t joints, std::uint32_t frame, float t)
		{
			std::vector<JointPose> result(joints);
			for (std::size_t joint = 0; joint < joints; ++joint)
			{
				const auto& a = clip.Poses[frame * joints + joint];
				const auto& b = clip.Poses[(frame + 1) * joints + joint];
				const auto mix = [t](float x, float y) { return x + (y - x) * t; };
				auto& out = result[joint];
				out.Position = { mix(a.Position.X, b.Position.X), mix(a.Position.Y, b.Position.Y), mix(a.Position.Z, b.Position.Z) };
				out.Scale = { mix(a.Scale.X, b.Scale.X), mix(a.Scale.Y, b.Scale.Y), mix(a.Scale.Z, b.Scale.Z) };
				const float dot = a.Rotation.X * b.Rotation.X + a.Rotation.Y * b.Rotation.Y + a.Rotation.Z * b.Rotation.Z +
					a.Rotation.W * b.Rotation.W;
				const float sign = dot < 0.0f ? -1.0f : 1.0f;
				Quat q{ mix(a.Rotation.X, sign * b.Rotation.X), mix(a.Rotation.Y, sign * b.Rotation.Y),
					mix(a.Rotation.Z, sign * b.Rotation.Z), mix(a.Rotation.W, sign * b.Rotation.W) };
				const float length = std::sqrt(q.X * q.X + q.Y * q.Y + q.Z * q.Z + q.W * q.W);
				out.Rotation = { q.X / length, q.Y / length, q.Z / length, q.W / length };
			}
			return result;
		}

		void CheckWalkerClip(const ModelSkeleton& skeleton, const ModelClip& clip, const char* file)
		{
			const auto joints = skeleton.Joints.size();
			const auto compressed = CompressedClip::Compress(skeleton, clip);
			RAVEN_CHECK(!compressed.Empty() && compressed.JointCount() == joints && compressed.Duration() == clip.Duration);
			const auto rawBytes = clip.Poses.size() * 10 * sizeof(float);
			std::printf("  %s '%s': %u frames, %zu bytes raw, %zu compressed\n", file, clip.Name.c_str(), clip.FrameCount,
				rawBytes, compressed.ByteSize());
			RAVEN_CHECK(compressed.ByteSize() < rawBytes);

			std::vector<JointPose> pose(joints);
			float atFrames = 0.0f;
			for (std::uint32_t frame = 0; frame < clip.FrameCount; ++frame)
			{
				compressed.Sample(static_cast<float>(ClipFrameTime(frame, clip.FrameCount, clip.Duration)), pose);
				atFrames = std::max(atFrames, PoseError(skeleton, { &clip.Poses[frame * joints], joints }, pose));
			}
			float between = 0.0f;
			for (std::uint32_t frame = 0; frame + 1 < clip.FrameCount; ++frame)
			{
				const double start = ClipFrameTime(frame, clip.FrameCount, clip.Duration);
				const double end = ClipFrameTime(frame + 1, clip.FrameCount, clip.Duration);
				for (const float t : { 0.25f, 0.5f, 0.75f })
				{
					compressed.Sample(static_cast<float>(start + (end - start) * t), pose);
					between = std::max(between, PoseError(skeleton, RawBetween(clip, joints, frame, t), pose));
				}
			}
			std::printf("  largest error: %.6f m at frames, %.6f m between them\n", atFrames, between);
			RAVEN_CHECK(atFrames <= Tolerance);
			RAVEN_CHECK(between <= Tolerance);

			// Time outside the clip holds its first and last poses.
			std::vector<JointPose> edge(joints);
			compressed.Sample(-1.0f, pose);
			compressed.Sample(0.0f, edge);
			RAVEN_CHECK(PoseError(skeleton, edge, pose) == 0.0f);
			compressed.Sample(clip.Duration + 5.0f, pose);
			compressed.Sample(clip.Duration, edge);
			RAVEN_CHECK(PoseError(skeleton, edge, pose) == 0.0f);
		}

		// Two joints; the child's X position equals the raw time, so any time the clip is sampled at reads back.
		ModelSkeleton LineSkeleton()
		{
			ModelSkeleton skeleton;
			skeleton.Joints.push_back({ "Root", "Root", -1, {} });
			skeleton.Joints.push_back({ "Tip", "Root/Tip", 0, {} });
			return skeleton;
		}

		ModelClip LineClip(double duration)
		{
			ModelClip clip;
			clip.Name = "Line";
			clip.Joints = { "Root", "Root/Tip" };
			clip.Duration = static_cast<float>(duration);
			clip.FrameCount = ClipFrameCount(duration);
			for (std::uint32_t frame = 0; frame < clip.FrameCount; ++frame)
			{
				clip.Poses.push_back({});
				JointPose tip;
				tip.Position = { static_cast<float>(ClipFrameTime(frame, clip.FrameCount, duration)), 0.0f, 0.0f };
				clip.Poses.push_back(tip);
			}
			return clip;
		}

		void CheckLastFrame()
		{
			// 1.01 s: 32 frames, the last 0.01 s after the one before it, not 1/30 s.
			const auto skeleton = LineSkeleton();
			const auto clip = LineClip(1.01);
			RAVEN_CHECK(clip.FrameCount == 32);
			const auto compressed = CompressedClip::Compress(skeleton, clip);
			std::vector<JointPose> pose(2);
			float error = 0.0f;
			for (int step = 0; step <= 1010; ++step)
			{
				const float time = step / 1000.0f;
				compressed.Sample(time, pose);
				error = std::max(error, std::abs(pose[1].Position.X - time));
			}
			std::printf("  1.01 s line: largest time error %.6f m\n", error);
			RAVEN_CHECK(error <= Tolerance);

			// One frame (a pose clip): every time reads it.
			const auto still = CompressedClip::Compress(skeleton, LineClip(0.0));
			RAVEN_CHECK(still.Duration() == 0.0f);
			still.Sample(3.0f, pose);
			RAVEN_CHECK(std::abs(pose[1].Position.X) <= Tolerance);
		}

		void CheckRefusals()
		{
			const auto skeleton = LineSkeleton();
			auto renamed = LineClip(1.0);
			renamed.Joints[1] = "Root/Other";
			RAVEN_CHECK_THROWS(CompressedClip::Compress(skeleton, renamed));
			auto shortClip = LineClip(1.0);
			shortClip.Poses.pop_back();
			RAVEN_CHECK_THROWS(CompressedClip::Compress(skeleton, shortClip));
			auto notFinite = LineClip(1.0);
			notFinite.Poses[3].Position.Y = std::numeric_limits<float>::quiet_NaN();
			RAVEN_CHECK_THROWS(CompressedClip::Compress(skeleton, notFinite));
			auto wrongLength = LineClip(1.0);
			wrongLength.Duration = 2.0f;
			RAVEN_CHECK_THROWS(CompressedClip::Compress(skeleton, wrongLength));

			const auto compressed = CompressedClip::Compress(skeleton, LineClip(1.0));
			std::vector<JointPose> tooFew(1);
			RAVEN_CHECK_THROWS(compressed.Sample(0.5f, tooFew));
			const CompressedClip empty;
			std::vector<JointPose> pose(2);
			RAVEN_CHECK_THROWS(empty.Sample(0.5f, pose));

			auto moved = CompressedClip::Compress(skeleton, LineClip(1.0));
			const CompressedClip target = std::move(moved);
			RAVEN_CHECK(moved.Empty() && !target.Empty() && target.JointCount() == 2);
		}
	}
}

int main()
{
	return RavenTests::Run("ClipCompressionTests", []
	{
		using namespace Raven;
		for (const char* file : RavenTests::Files)
		{
			const std::filesystem::path path = file;
			const auto bytes = ReadModelBytes(path);
			const auto skeleton = ReadModelSkeleton(bytes, path);
			for (const auto& name : ListModelClips(bytes, path))
				RavenTests::CheckWalkerClip(skeleton, DecodeModelClip(bytes, path, name), file);
		}
		RavenTests::CheckLastFrame();
		RavenTests::CheckRefusals();
	});
}
