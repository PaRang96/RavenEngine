#include "Animation/JointView.hpp"

#include "Animation/Animators.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Scene/Scene.hpp"

#include <stdexcept>

namespace Raven
{
	namespace
	{
		// Metres: a joint's cross is visible beside a human-sized character without hiding its bones.
		constexpr float JointAxisLength = 0.04f;
		constexpr std::uint32_t BoneColor = PackDebugColor(1.0f, 0.85f, 0.2f);
		constexpr std::uint32_t AxisColors[3] = { PackDebugColor(1.0f, 0.2f, 0.2f), PackDebugColor(0.2f, 1.0f, 0.2f),
			PackDebugColor(0.3f, 0.5f, 1.0f) };

		Vec3 Point(const Mat4& matrix, Vec3 point)
		{
			const auto result = matrix * Vec4{ point.X, point.Y, point.Z, 1.0f };
			return { result.X, result.Y, result.Z };
		}
	}

	std::vector<Mat4> JointModelMatrices(const ModelSkeleton& skeleton, std::span<const JointPose> poses)
	{
		std::vector<Mat4> result(skeleton.Joints.size());
		JointModelMatrices(skeleton, poses, result);
		return result;
	}

	void JointModelMatrices(const ModelSkeleton& skeleton, std::span<const JointPose> poses, std::span<Mat4> matrices)
	{
		if (poses.size() != skeleton.Joints.size() || matrices.size() != poses.size())
			throw std::invalid_argument("A pose needs one transform per joint");
		for (std::size_t joint = 0; joint < poses.size(); ++joint)
		{
			const auto local = JointPoseMatrix(poses[joint]);
			// Parents come first (ModelSkeleton).
			const auto parent = skeleton.Joints[joint].Parent;
			matrices[joint] = parent < 0 ? local : matrices[static_cast<std::size_t>(parent)] * local;
		}
	}

	void AddSkeletonLines(const ModelSkeleton& skeleton, std::span<const Mat4> pose, const Mat4& world,
		std::vector<DebugLineVertex>& lines)
	{
		for (std::size_t joint = 0; joint < pose.size() && joint < skeleton.Joints.size(); ++joint)
		{
			const auto placed = world * pose[joint];
			const auto origin = Point(placed, {});
			const auto parent = skeleton.Joints[joint].Parent;
			if (parent >= 0)
			{
				lines.push_back({ Point(world * pose[static_cast<std::size_t>(parent)], {}), BoneColor });
				lines.push_back({ origin, BoneColor });
			}
			for (int axis = 0; axis < 3; ++axis)
			{
				Vec3 direction{};
				(axis == 0 ? direction.X : axis == 1 ? direction.Y : direction.Z) = JointAxisLength;
				lines.push_back({ origin, AxisColors[axis] });
				lines.push_back({ Point(placed, direction), AxisColors[axis] });
			}
		}
	}

	void AddJointLines(const Scene& scene, const PoseStore& poses, std::vector<DebugLineVertex>& lines)
	{
		for (const auto& posed : poses.GetPosed())
			if (const auto* world = scene.FindComponent<ECS::WorldTransformComponent>(posed.Entity))
				AddSkeletonLines(**posed.Skeleton, posed.Joints, world->World, lines);
	}
}
