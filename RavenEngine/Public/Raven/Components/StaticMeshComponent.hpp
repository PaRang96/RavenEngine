#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>

namespace Raven::ECS
{
	// Whether a mesh casts shadows (docs/VisualQualityDesign.md, V6b). Pinned values, only appended.
	enum class MeshShadows : std::uint8_t
	{
		// Seen, and casts shadows from the sun and local lights.
		On = 0,
		// Seen, but casts no shadow: a flame or bulb beside its own light, small clutter.
		Off = 1,
		// Unseen, but casts shadows: a cheaper stand-in for a detailed mesh's shadow, or a shape that shades
		// a scene from outside the view.
		Only = 2,
	};

	struct StaticMeshComponent : Component
	{
		// Persistent mesh identity (docs/DataModelDesign.md, FD-09). The render world resolves it to
		// renderer geometry when the component changes; an unusable reference draws nothing.
		AssetRef<MeshAsset> Mesh;
		Vec4 Tint{ 1.0f, 1.0f, 1.0f, 1.0f };
		MeshShadows Shadows = MeshShadows::On;

		RAVEN_COMPONENT(Raven::ECS::StaticMeshComponent, Mesh, Tint, Shadows);
		RAVEN_COMPONENT_DISPLAY(
			Field("Tint").Color(),
			Field("Shadows").Choices("On, Off, Only"));
	};
}
