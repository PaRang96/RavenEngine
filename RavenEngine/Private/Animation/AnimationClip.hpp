#pragma once

#include "Animation/CompressedClip.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Core/Api.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	// The way a clip moves its character over the ground (docs/CharactersDesign.md, CH3). Taken from the raw samples when
	// the clip loads, so the fixed step reads two of them instead of a whole pose.
	struct GroundPath
	{
		// The clip's joint that carries the movement: the first from the top that moves over the ground, which is the root
		// joint of some rigs and the hips of others.
		std::uint32_t Joint = 0;
		// Where that joint is in the character's space at each sample, with Z at 0. Empty for a clip that stays in place.
		std::vector<Vec3> Samples;
		// A metre along the character's X and Y, in the space of the joint's parent.
		Vec3 AlongX;
		Vec3 AlongY;
	};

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
		GroundPath Path;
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
		static constexpr std::uint16_t NoTarget = 0xffff;

		// NoTarget for a joint only part of a skeleton leaves out (JointChain).
		std::vector<std::uint16_t> Targets;
		// Per clip joint, 0 for one without a target, which is then not sampled; empty when all have one.
		std::vector<std::uint8_t> Wanted;
	};

	// Matches the clip's joints to the skeleton's by name path. Refuses, with the reason, a clip that names a joint the
	// skeleton lacks or whose rest pose for a joint differs from the skeleton's (decision (a)).
	RAVEN_API std::expected<ClipBinding, std::string> BindClip(const ModelSkeleton& skeleton, const AnimationClip& clip);

	// The clip's pose at `time` seconds (clamped to it) in the skeleton's joint order: `poses` holds one per skeleton
	// joint and must already hold the poses of joints the clip does not name (the rest pose, or another clip's);
	// `scratch` holds one per clip joint.
	RAVEN_API void SampleBound(const AnimationClip& clip, const ClipBinding& binding, float time,
		std::span<JointPose> scratch, std::span<JointPose> poses);

	// The sample a clip's pose at `time` starts from, and how far it is towards the next, for `frames` samples `rate` a
	// second and a last one at the clip's end, as CompressedClip::Sample interpolates: between two samples, and over the
	// last, shorter interval, between the last two.
	RAVEN_API std::pair<std::size_t, float> SampleInterval(const AnimationClip& clip, std::size_t frames, float time, float rate) noexcept;

	// Some of a clip's tracks decoded once at each of its samples (at ClipSampleRate, then one at its end): per sample,
	// one pose for each track in Tracks. Empty for a clip that decodes as it plays.
	struct KeptSamples
	{
		std::span<const std::uint16_t> Tracks;
		std::span<const JointPose> Frames;
	};

	// The kept tracks' poses at `time`, interpolated between their two samples, put on the joints `binding` gives them:
	// what SampleBound gives those joints, within rounding, without decoding the clip.
	RAVEN_API void SampleKept(const AnimationClip& clip, const ClipBinding& binding, KeptSamples kept, float time,
		std::span<JointPose> poses) noexcept;

	// How far the clip has moved over the ground by `time` seconds (clamped to it), from its start.
	RAVEN_API Vec3 GroundOffset(const AnimationClip& clip, float time) noexcept;

	// Takes that movement out of the pose SampleBound gave at `time`, so the character stays where it began.
	RAVEN_API void HoldInPlace(const AnimationClip& clip, const ClipBinding& binding, float time,
		std::span<JointPose> poses) noexcept;

	// Blends `to` into `from`, joint by joint: `weight` 0 keeps `from`, 1 gives `to`. Positions and scales blend
	// linearly, rotations along the shorter arc.
	RAVEN_API void BlendPoses(std::span<JointPose> from, std::span<const JointPose> to, float weight) noexcept;
}
