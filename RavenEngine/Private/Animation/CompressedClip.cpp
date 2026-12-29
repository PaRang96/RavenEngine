#include "Animation/CompressedClip.hpp"

#include "Assets/ModelFile.hpp"

#include <acl/compression/compress.h>
#include <acl/compression/pre_process.h>
#include <acl/compression/track_array.h>
#include <acl/core/ansi_allocator.h>
#include <acl/decompression/decompress.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>

namespace Raven
{
	namespace
	{
		// ACL's compressed data starts on this boundary (acl::compressed_tracks).
		constexpr std::size_t DataAlignment = alignof(acl::compressed_tracks);

		bool Finite(const JointPose& pose) noexcept
		{
			const float values[] = { pose.Position.X, pose.Position.Y, pose.Position.Z, pose.Rotation.X, pose.Rotation.Y,
				pose.Rotation.Z, pose.Rotation.W, pose.Scale.X, pose.Scale.Y, pose.Scale.Z };
			return std::all_of(std::begin(values), std::end(values), [](float value) { return std::isfinite(value); });
		}

		// Writes ACL's decompressed joints into Raven's poses.
		struct PoseWriter final : acl::track_writer
		{
			JointPose* Poses = nullptr;
			// Per joint, whether it is wanted; null for all of them.
			const std::uint8_t* Wanted = nullptr;

			constexpr bool Skips(std::uint32_t track) const { return Wanted && Wanted[track] == 0; }
			constexpr bool skip_track_rotation(std::uint32_t track) const { return Skips(track); }
			constexpr bool skip_track_translation(std::uint32_t track) const { return Skips(track); }
			constexpr bool skip_track_scale(std::uint32_t track) const { return Skips(track); }

			void RTM_SIMD_CALL write_rotation(std::uint32_t track, rtm::quatf_arg0 rotation)
			{
				Poses[track].Rotation = { rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation),
					rtm::quat_get_w(rotation) };
			}

			void RTM_SIMD_CALL write_translation(std::uint32_t track, rtm::vector4f_arg0 translation)
			{
				Poses[track].Position = { rtm::vector_get_x(translation), rtm::vector_get_y(translation),
					rtm::vector_get_z(translation) };
			}

			void RTM_SIMD_CALL write_scale(std::uint32_t track, rtm::vector4f_arg0 scale)
			{
				Poses[track].Scale = { rtm::vector_get_x(scale), rtm::vector_get_y(scale), rtm::vector_get_z(scale) };
			}
		};

		const acl::compressed_tracks& Tracks(const std::byte* data) noexcept
		{
			return *std::launder(reinterpret_cast<const acl::compressed_tracks*>(data));
		}
	}

	void CompressedClip::AlignedDelete::operator()(std::byte* data) const noexcept
	{
		::operator delete[](data, std::align_val_t{ DataAlignment });
	}

	CompressedClip::CompressedClip() noexcept = default;
	CompressedClip::CompressedClip(CompressedClip&&) noexcept = default;
	CompressedClip& CompressedClip::operator=(CompressedClip&&) noexcept = default;
	CompressedClip::~CompressedClip() = default;

	CompressedClip CompressedClip::Compress(const ModelSkeleton& skeleton, const ModelClip& clip)
	{
		const auto jointCount = skeleton.Joints.size();
		if (jointCount == 0 || jointCount > MaxSkeletonJoints)
			throw std::runtime_error("Clip '" + clip.Name + "': its skeleton has " + std::to_string(jointCount) +
				" joints; a clip needs 1 to " + std::to_string(MaxSkeletonJoints));
		if (clip.Joints.size() != jointCount)
			throw std::runtime_error("Clip '" + clip.Name + "' names " + std::to_string(clip.Joints.size()) +
				" joints, but its skeleton has " + std::to_string(jointCount));
		for (std::size_t joint = 0; joint < jointCount; ++joint)
		{
			if (clip.Joints[joint] != skeleton.Joints[joint].Path)
				throw std::runtime_error("Clip '" + clip.Name + "' names joint '" + clip.Joints[joint] + "' where its skeleton has '" +
					skeleton.Joints[joint].Path + "'");
		}
		if (clip.FrameCount == 0 || clip.Poses.size() != std::size_t{ clip.FrameCount } * jointCount)
			throw std::runtime_error("Clip '" + clip.Name + "' holds " + std::to_string(clip.Poses.size()) + " poses for " +
				std::to_string(clip.FrameCount) + " frames of " + std::to_string(jointCount) + " joints");
		if (!std::isfinite(clip.Duration) || clip.Duration < 0.0f ||
			ClipFrameCount(clip.Duration) != clip.FrameCount)
			throw std::runtime_error("Clip '" + clip.Name + "' lasts " + std::to_string(clip.Duration) + " s, which is not " +
				std::to_string(clip.FrameCount) + " frames at the clip rate");
		if (!std::all_of(clip.Poses.begin(), clip.Poses.end(), Finite))
			throw std::runtime_error("Clip '" + clip.Name + "' has a pose that is not a finite number");

		acl::ansi_allocator allocator;
		// ACL samples a clip at one rate throughout; Raven's last frame falls on the clip's end, which can be nearer than
		// one frame to the one before it. Sample maps time onto ACL's even frames, which interpolates the same way.
		acl::track_array_vqvf tracks(allocator, static_cast<std::uint32_t>(jointCount));
		for (std::size_t joint = 0; joint < jointCount; ++joint)
		{
			acl::track_desc_transformf desc;
			desc.output_index = static_cast<std::uint32_t>(joint);
			desc.parent_index = skeleton.Joints[joint].Parent < 0 ? acl::k_invalid_track_index
																	: static_cast<std::uint32_t>(skeleton.Joints[joint].Parent);
			desc.precision = ClipPrecision;
			desc.shell_distance = ClipShellDistance;
			auto track = acl::track_vqvf::make_reserve(desc, allocator, clip.FrameCount, ClipSampleRate);
			for (std::uint32_t frame = 0; frame < clip.FrameCount; ++frame)
			{
				const auto& pose = clip.Poses[std::size_t{ frame } * jointCount + joint];
				const auto rotation = rtm::quat_normalize(
					rtm::quat_set(pose.Rotation.X, pose.Rotation.Y, pose.Rotation.Z, pose.Rotation.W));
				track[frame] = rtm::vqv_set(rotation, rtm::vector_set(pose.Position.X, pose.Position.Y, pose.Position.Z),
					rtm::vector_set(pose.Scale.X, pose.Scale.Y, pose.Scale.Z));
			}
			tracks[static_cast<std::uint32_t>(joint)] = std::move(track);
		}

		// The recommended clean-up: rotations normalized and exact where that stays within the precision, and constant or
		// rest-valued joints found; ACL never changes the samples beyond the precision.
		acl::pre_process_settings_t preProcess;
		preProcess.actions = acl::pre_process_actions::recommended;
		preProcess.precision_policy = acl::pre_process_precision_policy::lossy;
		if (const auto result = acl::pre_process_track_list(allocator, preProcess, tracks); result.any())
			throw std::runtime_error("Clip '" + clip.Name + "': ACL could not prepare it: " + result.c_str());

		const auto settings = acl::get_default_compression_settings();
		acl::output_stats stats;
		acl::compressed_tracks* compressed = nullptr;
		if (const auto result = acl::compress_track_list(allocator, tracks, settings, compressed, stats); result.any())
			throw std::runtime_error("Clip '" + clip.Name + "': ACL could not compress it: " + result.c_str());

		CompressedClip output;
		output.Size = compressed->get_size();
		output.Data.reset(static_cast<std::byte*>(::operator new[](output.Size, std::align_val_t{ DataAlignment })));
		std::memcpy(output.Data.get(), compressed, output.Size);
		allocator.deallocate(compressed, output.Size);
		if (const auto result = Tracks(output.Data.get()).is_valid(true); result.any())
			throw std::runtime_error("Clip '" + clip.Name + "': ACL's compressed data is not valid: " + result.c_str());
		output.Joints = static_cast<std::uint32_t>(jointCount);
		output.Frames = clip.FrameCount;
		output.Length = clip.Duration;
		return output;
	}

	void CompressedClip::Sample(float time, std::span<JointPose> poses, std::span<const std::uint8_t> wanted) const
	{
		if (Empty())
			throw std::logic_error("CompressedClip::Sample: the clip is empty");
		if (poses.size() != Joints)
			throw std::invalid_argument("CompressedClip::Sample: " + std::to_string(poses.size()) + " poses for " +
				std::to_string(Joints) + " joints");
		if (!wanted.empty() && wanted.size() != Joints)
			throw std::invalid_argument("CompressedClip::Sample: the wanted joints are not the clip's");

		// Raven's frames sit 1/ClipSampleRate apart except the last, which sits at the clip's end; ACL's are all even. Time
		// inside the last interval is stretched onto ACL's last even interval, so both interpolate between the same frames.
		double seconds = std::clamp(static_cast<double>(std::isfinite(time) ? time : 0.0f), 0.0, static_cast<double>(Length));
		if (Frames >= 2)
		{
			const double lastStart = (Frames - 2) / static_cast<double>(ClipSampleRate);
			const double lastLength = static_cast<double>(Length) - lastStart;
			if (seconds > lastStart && lastLength > 0.0)
				seconds = lastStart + (seconds - lastStart) / lastLength / static_cast<double>(ClipSampleRate);
		}
		else
		{
			seconds = 0.0;
		}

		acl::decompression_context<acl::default_transform_decompression_settings> context;
		if (!context.initialize(Tracks(Data.get())))
			throw std::runtime_error("CompressedClip::Sample: ACL could not read the clip");
		context.seek(static_cast<float>(seconds), acl::sample_rounding_policy::none);
		PoseWriter writer;
		writer.Poses = poses.data();
		writer.Wanted = wanted.empty() ? nullptr : wanted.data();
		context.decompress_tracks(writer);
	}
}
