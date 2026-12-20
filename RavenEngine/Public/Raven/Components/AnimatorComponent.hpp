#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"

namespace Raven::ECS
{
	// A character's skeleton, posed in its entity's space (docs/SkeletalAnimationDesign.md). The model's skinned meshes are
	// the entity's own StaticMeshComponent or its children's; A1 shows the skeleton in its rest pose (the joint view), and
	// A2 adds what plays on it.
	struct AnimatorComponent : Component
	{
		AssetRef<SkeletonAsset> Skeleton;

		RAVEN_COMPONENT(Raven::ECS::AnimatorComponent, Skeleton);
	};
}
