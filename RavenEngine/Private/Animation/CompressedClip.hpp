#pragma once

#include "Raven/Core/Api.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace Raven
{
	struct JointPose;
	struct ModelClip;
	struct ModelSkeleton;

	// One clip compressed by ACL (docs/SkeletalAnimationDesign.md, AN-C (c) and A2): its poses, one per joint of its
	// file's skeleton, at any time. Compression keeps every joint within ClipPrecision metres of the raw samples, measured
	// on points ClipShellDistance metres from each joint in model space. Only this class's source includes ACL.
	class CompressedClip
	{
	public:
		// The error ACL keeps clips within: ACL's default, a tenth of a millimetre, in Raven's metres.
		static constexpr float ClipPrecision = 0.0001f;
		// Where the error is measured: ACL's default, 3 cm from each joint, the size of a character's skin around a bone.
		static constexpr float ClipShellDistance = 0.03f;

		RAVEN_API CompressedClip() noexcept;
		RAVEN_API CompressedClip(CompressedClip&&) noexcept;
		RAVEN_API CompressedClip& operator=(CompressedClip&&) noexcept;
		RAVEN_API ~CompressedClip();

		// Compresses `clip`, which is sampled over `skeleton`, its own file's: the clip names the skeleton's joint paths,
		// in its order. Throws std::runtime_error when they differ, a sample is not finite, or ACL fails.
		RAVEN_API static CompressedClip Compress(const ModelSkeleton& skeleton, const ModelClip& clip);

		bool Empty() const noexcept { return Data == nullptr; }
		std::uint32_t JointCount() const noexcept { return Joints; }
		float Duration() const noexcept { return Length; }
		// Its samples: 1/ClipSampleRate seconds apart, except the last, which is at Duration.
		std::uint32_t FrameCount() const noexcept { return Frames; }
		// The compressed data's size in bytes.
		std::size_t ByteSize() const noexcept { return Size; }

		// The pose at `time` seconds, clamped to the clip, one per joint into `poses`, which holds JointCount. Between
		// two samples the pose is interpolated, as the raw samples would be. Safe to call from several threads at once.
		// With `wanted`, one per joint, a joint whose value is 0 is left out of the work and of `poses`.
		RAVEN_API void Sample(float time, std::span<JointPose> poses, std::span<const std::uint8_t> wanted = {}) const;

	private:
		struct AlignedDelete
		{
			void operator()(std::byte* data) const noexcept;
		};

		std::unique_ptr<std::byte[], AlignedDelete> Data;
		std::size_t Size = 0;
		std::uint32_t Joints = 0;
		std::uint32_t Frames = 0;
		float Length = 0.0f;
	};
}
