#include "Animation/AnimationClip.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>

namespace Raven
{
	namespace
	{
		float Difference(Vec3 a, Vec3 b) noexcept
		{
			return std::max({ std::abs(a.X - b.X), std::abs(a.Y - b.Y), std::abs(a.Z - b.Z) });
		}

		// The angle between two rotations, in radians.
		float Angle(Quat a, Quat b) noexcept
		{
			const float dot = std::abs(a.X * b.X + a.Y * b.Y + a.Z * b.Z + a.W * b.W);
			return 2.0f * std::acos(std::min(dot, 1.0f));
		}

		// Where `joint` is over the ground in each frame, below `parent`, the joints above it.
		std::vector<Vec3> GroundSamples(const ModelClip& clip, std::size_t joints, std::size_t joint, const Mat4& parent)
		{
			std::vector<Vec3> samples;
			samples.reserve(clip.FrameCount);
			for (std::size_t frame = 0; frame < clip.FrameCount; ++frame)
			{
				const auto place = parent * JointPoseMatrix(clip.Poses[frame * joints + joint]);
				samples.push_back({ place(0, 3), place(1, 3), 0.0f });
			}
			return samples;
		}

		GroundPath FindGroundPath(const ModelSkeleton& skeleton, const ModelClip& clip)
		{
			const auto count = skeleton.Joints.size();
			if (count == 0 || clip.FrameCount < 2)
				return {};
			// Down from the top while each joint has one below it: past a fork it is a limb that moves, not the character.
			auto parent = Mat4::Identity();
			for (std::size_t joint = 0;;)
			{
				auto samples = GroundSamples(clip, count, joint, parent);
				if (std::ranges::any_of(samples, [&](Vec3 at) { return Difference(at, samples.front()) > RestPositionTolerance; }))
				{
					// The rows of the parent's inverse are the cross products of its columns over their volume.
					const auto column = [&parent](std::size_t index)
					{
						return Vec3{ parent(0, index), parent(1, index), parent(2, index) };
					};
					const Vec3 yz = Cross(column(1), column(2)), zx = Cross(column(2), column(0)), xy = Cross(column(0), column(1));
					const float volume = Dot(column(0), yz);
					if (volume == 0.0f)
						return {};
					return { static_cast<std::uint32_t>(joint), std::move(samples), Vec3{ yz.X, zx.X, xy.X } * (1.0f / volume),
						Vec3{ yz.Y, zx.Y, xy.Y } * (1.0f / volume) };
				}
				std::size_t below = 0, only = 0;
				for (std::size_t other = joint + 1; other < count; ++other)
					if (skeleton.Joints[other].Parent == static_cast<std::int32_t>(joint))
					{
						++below;
						only = other;
					}
				if (below != 1)
					return {};
				parent = parent * JointPoseMatrix(clip.Poses[joint]);
				joint = only;
			}
		}
	}

	AnimationClip MakeAnimationClip(const ModelSkeleton& skeleton, const ModelClip& clip)
	{
		AnimationClip result;
		result.Compressed = CompressedClip::Compress(skeleton, clip);
		result.Path = FindGroundPath(skeleton, clip);
		result.Name = clip.Name;
		result.Joints.reserve(skeleton.Joints.size());
		result.Rest.reserve(skeleton.Joints.size());
		for (const auto& joint : skeleton.Joints)
		{
			result.Joints.push_back(joint.Path);
			result.Rest.push_back(joint.Rest);
		}
		return result;
	}

	std::expected<ClipBinding, std::string> BindClip(const ModelSkeleton& skeleton, const AnimationClip& clip)
	{
		std::unordered_map<std::string_view, std::uint16_t> byPath;
		byPath.reserve(skeleton.Joints.size());
		for (std::size_t index = 0; index < skeleton.Joints.size(); ++index)
			byPath.emplace(skeleton.Joints[index].Path, static_cast<std::uint16_t>(index));
		ClipBinding binding;
		binding.Targets.reserve(clip.Joints.size());
		for (std::size_t index = 0; index < clip.Joints.size(); ++index)
		{
			const auto found = byPath.find(clip.Joints[index]);
			if (found == byPath.end())
				return std::unexpected(std::format("clip \"{}\" moves joint \"{}\", which the skeleton does not have",
					clip.Name, clip.Joints[index]));
			const auto& rest = skeleton.Joints[found->second].Rest;
			const auto& clipRest = clip.Rest[index];
			const float moved = Difference(rest.Position, clipRest.Position);
			const float turned = Angle(rest.Rotation, clipRest.Rotation);
			const float scaled = Difference(rest.Scale, clipRest.Scale);
			if (!(moved <= RestPositionTolerance && turned <= RestRotationTolerance && scaled <= RestScaleTolerance))
				return std::unexpected(std::format("clip \"{}\" was made on another rest pose: joint \"{}\" differs by "
					"{:.4f} m, {:.4f} rad and {:.4f} in scale", clip.Name, clip.Joints[index], moved, turned, scaled));
			binding.Targets.push_back(found->second);
		}
		return binding;
	}

	void SampleBound(const AnimationClip& clip, const ClipBinding& binding, float time, std::span<JointPose> scratch,
		std::span<JointPose> poses)
	{
		const auto count = clip.Compressed.JointCount();
		clip.Compressed.Sample(time, scratch.first(count), binding.Wanted);
		for (std::uint32_t index = 0; index < count; ++index)
			if (binding.Targets[index] != ClipBinding::NoTarget)
				poses[binding.Targets[index]] = scratch[index];
	}

	Vec3 GroundOffset(const AnimationClip& clip, float time) noexcept
	{
		const auto& samples = clip.Path.Samples;
		if (samples.empty())
			return {};
		const float frame = std::max(time, 0.0f) * ClipSampleRate;
		const auto last = samples.size() - 1;
		if (!(frame < static_cast<float>(last)))
			return samples[last] - samples.front();
		const auto index = static_cast<std::size_t>(frame);
		const float start = static_cast<float>(index);
		// The last sample is at the clip's end, which may come sooner than a whole frame after the one before.
		const float next = index + 1 == last ? clip.Compressed.Duration() * ClipSampleRate : start + 1.0f;
		const float share = std::min((frame - start) / (next - start), 1.0f);
		return samples[index] + (samples[index + 1] - samples[index]) * share - samples.front();
	}

	void HoldInPlace(const AnimationClip& clip, const ClipBinding& binding, float time, std::span<JointPose> poses) noexcept
	{
		if (clip.Path.Samples.empty() || binding.Targets[clip.Path.Joint] == ClipBinding::NoTarget)
			return;
		const auto moved = GroundOffset(clip, time);
		auto& pose = poses[binding.Targets[clip.Path.Joint]];
		pose.Position = pose.Position - clip.Path.AlongX * moved.X - clip.Path.AlongY * moved.Y;
	}

	void BlendPoses(std::span<JointPose> from, std::span<const JointPose> to, float weight) noexcept
	{
		const auto count = std::min(from.size(), to.size());
		for (std::size_t index = 0; index < count; ++index)
		{
			auto& pose = from[index];
			const auto& target = to[index];
			pose.Position = pose.Position + (target.Position - pose.Position) * weight;
			pose.Scale = pose.Scale + (target.Scale - pose.Scale) * weight;
			pose.Rotation = Nlerp(pose.Rotation, target.Rotation, weight);
		}
	}

	std::pair<std::size_t, float> SampleInterval(const AnimationClip& clip, std::size_t frames, float time, float rate) noexcept
	{
		if (frames < 2)
			return { 0, 0.0f };
		const float length = clip.Compressed.Duration();
		const float seconds = std::clamp(std::isfinite(time) ? time : 0.0f, 0.0f, length);
		const float lastStart = (frames - 2) / rate;
		if (seconds > lastStart && length > lastStart)
			return { frames - 2, (seconds - lastStart) / (length - lastStart) };
		const float at = seconds * rate;
		const auto frame = std::min(static_cast<std::size_t>(at), frames - 2);
		return { frame, at - static_cast<float>(frame) };
	}

	void SampleKept(const AnimationClip& clip, const ClipBinding& binding, KeptSamples kept, float time,
		std::span<JointPose> poses) noexcept
	{
		const auto count = kept.Tracks.size();
		if (count == 0)
			return;
		const auto frames = kept.Frames.size() / count;
		const auto [frame, share] = SampleInterval(clip, frames, time, ClipSampleRate);
		const auto* from = kept.Frames.data() + frame * count;
		const auto* to = frames >= 2 ? from + count : from;
		for (std::size_t index = 0; index < count; ++index)
		{
			auto& pose = poses[binding.Targets[kept.Tracks[index]]];
			pose.Position = from[index].Position + (to[index].Position - from[index].Position) * share;
			pose.Scale = from[index].Scale + (to[index].Scale - from[index].Scale) * share;
			pose.Rotation = Nlerp(from[index].Rotation, to[index].Rotation, share);
		}
	}
}
