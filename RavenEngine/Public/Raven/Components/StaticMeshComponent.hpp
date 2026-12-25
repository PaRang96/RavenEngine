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

	// Whether global illumination sees a mesh: blocks the light that bounces about the scene, adds its own colour to it and
	// shows in glossy reflections. Every mesh receives that light (docs/CrowdsDesign.md, CR4). Pinned values, only appended.
	enum class MeshBounce : std::uint8_t
	{
		// As On, except for the meshes of animated units: about as wide as the light's points are far apart, they would
		// switch them off and on as they walk, and the ground around them with them.
		Auto = 0,
		// Always, for a unit that must show up in it, such as a glowing one.
		On = 1,
		// Never: small clutter that moves.
		Off = 2,
	};

	struct StaticMeshComponent : Component
	{
		// Persistent mesh identity (docs/DataModelDesign.md, FD-09). The render world resolves it to
		// renderer geometry when the component changes; an unusable reference draws nothing.
		AssetRef<MeshAsset> Mesh;
		Vec4 Tint{ 1.0f, 1.0f, 1.0f, 1.0f };
		MeshShadows Shadows = MeshShadows::On;
		MeshBounce Bounce = MeshBounce::Auto;

		RAVEN_COMPONENT(Raven::ECS::StaticMeshComponent, Mesh, Tint, Shadows, Bounce);
		RAVEN_COMPONENT_DISPLAY(
			Field("Tint").Color(),
			Field("Shadows").Choices("On, Off, Only"),
			Field("Bounce").Choices("Auto, On, Off"));
	};
}
