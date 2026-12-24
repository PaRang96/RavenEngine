#pragma once

#include "Animation/CompressedClip.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Core/Api.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	// A clip as the runtime plays it (docs/SkeletalAnimationDesign.md, A2): compressed when it loads (T3), with the
	// joints it was sampled over, so that a skeleton from any model file binds to it by joint name path (decided
	// 2026-12-21, (a)).
	struct AnimationClip
	{
		std::string Name;
		// Its own file's skeleton, in the order of the poses it samples: each joint's name path and rest pose.
		std::vector<std::string> Joints;
		std::vector<JointPose> Rest;
		CompressedClip Compressed;
	};

	// Compresses `clip`, sampled over `skeleton`, its own file's. Throws as CompressedClip::Compress does.
	RAVEN_API AnimationClip MakeAnimationClip(const ModelSkeleton& skeleton, const ModelClip& clip);

	// How far a clip's rest pose may lie from a skeleton's for the clip to play on it (T19): a millimetre, a hundredth
	// of a radian, and a thousandth of scale. Exporters round, but a rig changed in earnest moves far more.
	inline constexpr float RestPositionTolerance = 0.001f;
	inline constexpr float RestRotationTolerance = 0.01f;
	inline constexpr float RestScaleTolerance = 0.001f;

	// Where each of a clip's joints lands on one skeleton: the skeleton's joint index, per clip joint, in the clip's
	// order. A skeleton joint no clip joint names keeps its rest pose.
	struct ClipBinding
	{
		std::vector<std::uint16_t> Targets;
	};

	// Matches the clip's joints to the skeleton's by name path. Refuses, with the reason, a clip that names a joint the
	// skeleton lacks or whose rest pose for a joint differs from the skeleton's (decision (a)).
	RAVEN_API std::expected<ClipBinding, std::string> BindClip(const ModelSkeleton& skeleton, const AnimationClip& clip);

	// The clip's pose at `time` seconds (clamped to it) in the skeleton's joint order: `poses` holds one per skeleton
	// joint and must already hold the poses of joints the clip does not name (the rest pose, or another clip's);
	// `scratch` holds one per clip joint.
	RAVEN_API void SampleBound(const AnimationClip& clip, const ClipBinding& binding, float time,
		std::span<JointPose> scratch, std::span<JointPose> poses);

	// Blends `to` into `from`, joint by joint: `weight` 0 keeps `from`, 1 gives `to`. Positions and scales blend
	// linearly, rotations along the shorter arc.
	RAVEN_API void BlendPoses(std::span<JointPose> from, std::span<const JointPose> to, float weight) noexcept;
}
