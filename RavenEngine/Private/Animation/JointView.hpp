#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/DebugLines.hpp"

#include <span>
#include <vector>

namespace Raven
{
	class PosedSkins;
	class PoseStore;
	class Scene;
	struct JointPose;
	struct ModelSkeleton;

	// The joint view (docs/SkeletalAnimationDesign.md, T14): every animated character's skeleton as lines, a bone from
	// each joint to its parent and a short axis cross at each joint (X red, Y green, Z blue), drawn over the meshes.

	// Joint-to-model matrices of one pose of `skeleton`: `poses` holds one pose per joint, in its order.
	RAVEN_API std::vector<Mat4> JointModelMatrices(const ModelSkeleton& skeleton, std::span<const JointPose> poses);
	// The same into `matrices`, which holds one per joint.
	RAVEN_API void JointModelMatrices(const ModelSkeleton& skeleton, std::span<const JointPose> poses,
		std::span<Mat4> matrices);
	// The lines of one skeleton in `pose` (JointModelMatrices), placed by `world`.
	RAVEN_API void AddSkeletonLines(const ModelSkeleton& skeleton, std::span<const Mat4> pose, const Mat4& world,
		std::vector<DebugLineVertex>& lines);
	// Every character the pose store posed this frame (A2), placed by its entity in the scene.
	RAVEN_API void AddJointLines(const Scene& scene, const PoseStore& poses, std::vector<DebugLineVertex>& lines);
	// The box of every skinned mesh, which culling and shadows use for it.
	RAVEN_API void AddSkinBounds(const Scene& scene, const PosedSkins& skins, std::vector<DebugLineVertex>& lines);
}
