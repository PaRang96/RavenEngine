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
	}

	AnimationClip MakeAnimationClip(const ModelSkeleton& skeleton, const ModelClip& clip)
	{
		AnimationClip result;
		result.Compressed = CompressedClip::Compress(skeleton, clip);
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
		clip.Compressed.Sample(time, scratch.first(count));
		for (std::uint32_t index = 0; index < count; ++index)
			poses[binding.Targets[index]] = scratch[index];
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
}
