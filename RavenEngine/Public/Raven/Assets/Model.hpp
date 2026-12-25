#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Math/Transform.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Raven
{
	// One node of an imported model (docs/RenderingContentDesign.md, FD-23), for building its hierarchy as
	// entities: a TransformComponent from Position, Rotation and Scale, a ParentComponent naming the entity
	// of Parent, and, for a part, a StaticMeshComponent with its mesh ID.
	struct ModelNode
	{
		std::string Name;
		// The name path the sidecar's part table uses.
		std::string Path;
		// An earlier node of the list; -1 for a top-level node.
		std::int32_t Parent = -1;
		Vec3 Position{};
		// Radians, in TransformComponent's order.
		Vec3 Rotation{};
		Vec3 Scale{ 1.0f, 1.0f, 1.0f };
		// The part's mesh asset; nil for a node that only groups parts.
		AssetId Part;
		// The part's own material file (glTF, docs/VisualQualityDesign.md, V-E); nil for FBX parts, which
		// take the entity's material.
		AssetId Material;
	};

	// One clip of a model file, by the name its sidecar records (docs/SkeletalAnimationDesign.md, T1).
	struct ModelClipEntry
	{
		std::string Name;
		AssetId Id;
	};

	// A model's parts that share a material, as one mesh in the model's space (docs/CrowdsDesign.md, CR2).
	struct ModelMergedMesh
	{
		AssetId Mesh;
		// As ModelNode::Material.
		AssetId Material;
	};

	struct ModelDescription
	{
		// The file's own ID: every part merged into one mesh, placed as in the model.
		AssetId Id;
		// Parents first.
		std::vector<ModelNode> Nodes;
		// The whole model as one mesh for each of its materials: fewer draws than its nodes, for models whose parts never
		// move or hide on their own, such as a crowd's units. Place them on the entity that holds the nodes, or its child.
		std::vector<ModelMergedMesh> Merged;
		// The model's skeleton (docs/SkeletalAnimationDesign.md, T1), posed in the model's space: an AnimatorComponent on
		// the entity that holds the nodes. Nil for a model without joints.
		AssetId Skeleton;
		// Its clips, in the sidecar's order; an AnimatorComponent on any skeleton whose joints they name plays them (A2).
		std::vector<ModelClipEntry> Clips;
	};

	// The model file at `source` (an FBX or glTF beside its sidecar), with each part's ID from the sidecar. A file
	// with one mesh is one node holding the file's own ID; a file with joints also names its skeleton. Throws when
	// the file has a part its sidecar does not list yet: the development content scan, or RavenSceneTool
	// import-model, adds it.
	RAVEN_API ModelDescription ReadModel(const std::filesystem::path& source);
}
