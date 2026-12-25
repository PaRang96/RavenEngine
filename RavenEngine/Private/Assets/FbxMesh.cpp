#include "Assets/FbxMesh.hpp"
#include "Assets/MeshTangents.hpp"
#include "Assets/ModelLods.hpp"

#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"

#include <ufbx.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace Raven
{
	namespace
	{
		// ufbx's working and result memory: room to weld MaxModelTriangles corners (about 2.9 GB), with headroom.
		constexpr std::size_t MaxParserBytes = 4ull * 1024 * 1024 * 1024;

		using SceneHandle = std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)>;

		[[noreturn]] void FbxError(const std::filesystem::path& path, const std::string& reason)
		{
			throw std::runtime_error("Cannot import FBX " + PathToUtf8(path) + ": " + reason);
		}

		// Model space keeps the conversion to the engine's axes and metres in the root, so every mesh is
		// baked into one model, as the file's own ID has always drawn it. Part space folds the conversion
		// into the nodes and geometry, so each node's transform relative to its parent is what an entity
		// holds and each part's vertices are in that node's own space (FD-23). Skeletons, skins and clips
		// always use part space: there the joints' transforms, the skins' bind matrices and the animated
		// transforms all carry metres, where model space leaves them in the file's units under a scaled root.
		struct LoadOptions
		{
			bool PartSpace = false;
			bool Geometry = true;
			bool Animation = false;
		};

		SceneHandle LoadScene(std::span<const std::byte> bytes, const std::filesystem::path& path, LoadOptions load)
		{
			if (bytes.empty())
				FbxError(path, "file is empty");
			if (bytes.size() > MaxModelFileBytes)
				FbxError(path, "file exceeds the import size limit");
			ufbx_load_opts options{};
			options.file_format = UFBX_FILE_FORMAT_FBX;
			options.ignore_animation = !load.Animation;
			options.generate_missing_normals = true;
			options.ignore_embedded = true;
			options.ignore_geometry = !load.Geometry;
			options.target_axes = ufbx_axes_right_handed_z_up;
			options.target_unit_meters = 1.0;
			if (load.PartSpace)
				options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
			options.node_depth_limit = 128;
			options.temp_allocator.memory_limit = MaxParserBytes;
			options.result_allocator.memory_limit = MaxParserBytes;
			ufbx_error error{};
			SceneHandle scene(ufbx_load_memory(bytes.data(), bytes.size(), &options, &error), &ufbx_free_scene);
			if (!scene)
			{
				char description[512]{};
				ufbx_format_error(description, sizeof(description), &error);
				FbxError(path, description);
			}
			return scene;
		}

		// A node name in a name path: '/' separates levels, and '#' starts a repeat number, so both are
		// escaped with a backslash, as is the backslash itself.
		std::string EscapeName(std::string_view name)
		{
			if (name.empty())
				return "(unnamed)";
			std::string result;
			for (const char character : name)
			{
				if (character == '/' || character == '#' || character == '\\')
					result += '\\';
				result += character;
			}
			return result;
		}

		struct NamedNode
		{
			const ufbx_node* Node = nullptr;
			std::string Path;
			std::int32_t Parent = -1;
		};

		// Every node under the root, parents first, each with its name path from the top level. Siblings
		// with one name are told apart by their order: the second is "Name#2".
		std::vector<NamedNode> NameNodes(const ufbx_scene& scene)
		{
			std::vector<NamedNode> result;
			const auto visit = [&](auto& self, const ufbx_node& parent, const std::string& parentPath, std::int32_t parentIndex) -> void
			{
				std::map<std::string, std::uint32_t> seen;
				for (const auto* child : parent.children)
				{
					auto name = EscapeName(std::string_view(child->name.data, child->name.length));
					if (const auto repeat = ++seen[name]; repeat > 1)
						name += '#' + std::to_string(repeat);
					auto path = parentPath.empty() ? name : parentPath + '/' + name;
					const auto index = static_cast<std::int32_t>(result.size());
					result.push_back({ child, path, parentIndex });
					self(self, *child, path, index);
				}
			};
			visit(visit, *scene.root_node, {}, -1);
			return result;
		}

		// The LODs among the file's nodes (docs/CrowdsDesign.md, CR2); `report` warns of names that match nothing.
		std::vector<LodLink> LinkNodes(std::span<const NamedNode> named, const std::filesystem::path& path, bool report = false)
		{
			std::vector<LodNode> nodes;
			for (const auto& entry : named)
				nodes.push_back({ std::string_view(entry.Node->name.data, entry.Node->name.length), entry.Parent,
					entry.Node->mesh != nullptr });
			std::vector<std::string> problems;
			auto links = LinkLods(nodes, problems);
			if (report)
				for (const auto& problem : problems)
					Log(LogLevel::Warning, PathToUtf8(path) + ": " + problem);
			return links;
		}

		using NodeVersions = PartVersions<const ufbx_node*>;

		// The part a node draws, with its LODs.
		NodeVersions VersionsOf(std::size_t node, std::span<const NamedNode> named, std::span<const LodLink> links)
		{
			NodeVersions result{ named[node].Node, {} };
			for (std::size_t index = 0; index < links.size(); ++index)
				if (links[index].Full == static_cast<std::int32_t>(node))
					result.Simpler.push_back({ links[index].Lod, named[index].Node });
			std::stable_sort(result.Simpler.begin(), result.Simpler.end(),
				[](const auto& left, const auto& right) { return left.Lod < right.Lod; });
			return result;
		}

		float VertexComponent(ufbx_real value, const std::filesystem::path& path)
		{
			if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
				FbxError(path, "vertex attribute is non-finite or exceeds the float range");
			return static_cast<float>(value);
		}

		float ColorComponent(ufbx_real value, const std::filesystem::path& path)
		{
			if (!std::isfinite(value))
				FbxError(path, "invalid vertex color");
			return static_cast<float>(std::clamp(value, ufbx_real{0}, ufbx_real{1}));
		}

		bool FiniteFloat(double value) noexcept
		{
			return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
		}

		// A node's transform relative to its parent, checked; `what` names it in the error.
		JointPose ToPose(const ufbx_transform& transform, const std::filesystem::path& path, const std::string& what)
		{
			const auto& t = transform.translation;
			const auto& r = transform.rotation;
			const auto& s = transform.scale;
			if (!FiniteFloat(t.x) || !FiniteFloat(t.y) || !FiniteFloat(t.z) || !FiniteFloat(s.x) || !FiniteFloat(s.y) ||
				!FiniteFloat(s.z) || !FiniteFloat(r.x) || !FiniteFloat(r.y) || !FiniteFloat(r.z) || !FiniteFloat(r.w))
				FbxError(path, what + " has a non-finite transform");
			const double length = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
			if (!(length > 0.0))
				FbxError(path, what + " has a zero rotation");
			return { { static_cast<float>(t.x), static_cast<float>(t.y), static_cast<float>(t.z) },
				{ static_cast<float>(r.x / length), static_cast<float>(r.y / length), static_cast<float>(r.z / length),
					static_cast<float>(r.w / length) },
				{ static_cast<float>(s.x), static_cast<float>(s.y), static_cast<float>(s.z) } };
		}

		Mat4 ToMat4(const ufbx_matrix& matrix, const std::filesystem::path& path)
		{
			Mat4 result = Mat4::Identity();
			for (std::size_t column = 0; column < 4; ++column)
				for (std::size_t row = 0; row < 3; ++row)
				{
					const double value = matrix.cols[column].v[row];
					if (!FiniteFloat(value))
						FbxError(path, "a skin's bind matrix is non-finite");
					result(row, column) = static_cast<float>(value);
				}
			return result;
		}

		// The file's joints (docs/SkeletalAnimationDesign.md, A1): every node a skin cluster binds or ufbx gives a
		// bone attribute (LimbNode, Root), and their ancestors, in NameNodes' order. Joint i of the skeleton, of
		// every palette and of every clip is Nodes[i].
		struct Joints
		{
			std::vector<NamedNode> Named;
			// Per joint, its entry in Named.
			std::vector<std::size_t> Nodes;
			std::unordered_map<const ufbx_node*, std::uint32_t> Index;

			std::string_view PathOf(std::uint32_t joint) const { return Named[Nodes[joint]].Path; }
		};

		Joints FindJoints(const ufbx_scene& scene, const std::filesystem::path& path)
		{
			Joints result;
			result.Named = NameNodes(scene);
			std::unordered_map<const ufbx_node*, std::size_t> named;
			for (std::size_t index = 0; index < result.Named.size(); ++index)
				named.emplace(result.Named[index].Node, index);
			std::vector<bool> joint(result.Named.size(), false);
			const auto mark = [&](const ufbx_node* node)
			{
				if (const auto found = named.find(node); found != named.end())
					joint[found->second] = true;
			};
			for (const auto* cluster : scene.skin_clusters)
				mark(cluster->bone_node);
			for (const auto& entry : result.Named)
				if (entry.Node->bone)
					mark(entry.Node);
			// Children follow their parents in the list, so walking it backwards reaches every ancestor.
			for (std::size_t index = result.Named.size(); index-- > 0;)
				if (joint[index] && result.Named[index].Parent >= 0)
					joint[static_cast<std::size_t>(result.Named[index].Parent)] = true;
			for (std::size_t index = 0; index < result.Named.size(); ++index)
				if (joint[index])
				{
					result.Index.emplace(result.Named[index].Node, static_cast<std::uint32_t>(result.Nodes.size()));
					result.Nodes.push_back(index);
				}
			if (result.Nodes.size() > MaxSkeletonJoints)
				FbxError(path, "its skeleton has " + std::to_string(result.Nodes.size()) + " joints; at most " +
					std::to_string(MaxSkeletonJoints) + " are supported");
			return result;
		}

		// How one mesh's vertices name palette entries (T4): per cluster of its skin, or one joint the whole mesh
		// follows (a static mesh under a joint, in a merge with skinned meshes). Neither for a static mesh.
		struct MeshSkin
		{
			const ufbx_skin_deformer* Skin = nullptr;
			std::vector<std::uint32_t> ClusterEntries;
			std::optional<std::uint32_t> RigidEntry;

			bool IsSkinned() const noexcept
			{
				return Skin || RigidEntry;
			}
		};

		bool HasSkin(const ufbx_mesh& mesh) noexcept
		{
			return mesh.skin_deformers.count != 0 && mesh.skin_deformers[0]->clusters.count != 0;
		}

		// `geometry` maps the mesh's own vertices to the space the decode stores them in, so each cluster's matrix
		// from mesh vertices to its bone becomes one from stored vertices to the bone. `place` is the node whose place the
		// mesh takes: its own, or for a LOD the full mesh's.
		MeshSkin BindMesh(const ufbx_node& node, const ufbx_node& place, const ufbx_matrix& geometry, const Joints& joints,
			SkinPaletteBuilder& palette, const std::filesystem::path& path)
		{
			const auto& mesh = *node.mesh;
			if (mesh.skin_deformers.count > 1)
				FbxError(path, "a mesh has more than one skin");
			MeshSkin result;
			const auto toGeometry = ufbx_matrix_invert(&geometry);
			if (HasSkin(mesh))
			{
				result.Skin = mesh.skin_deformers[0];
				for (const auto* cluster : result.Skin->clusters)
				{
					const auto joint = cluster->bone_node ? joints.Index.find(cluster->bone_node) : joints.Index.end();
					if (joint == joints.Index.end())
						FbxError(path, "a skin cluster has no bone");
					const auto inverseBind = ufbx_matrix_mul(&cluster->geometry_to_bone, &toGeometry);
					result.ClusterEntries.push_back(palette.Add(joint->second, joints.PathOf(joint->second),
						ToMat4(inverseBind, path), path));
				}
				return result;
			}
			// A static mesh in a skinned merge follows its nearest joint, as it would as that joint's child.
			for (const auto* parent = &place; parent; parent = parent->parent)
				if (const auto joint = joints.Index.find(parent); joint != joints.Index.end())
				{
					const auto inverseBind = ufbx_matrix_invert(&parent->node_to_world);
					result.RigidEntry = palette.Add(joint->second, joints.PathOf(joint->second), ToMat4(inverseBind, path), path);
					return result;
				}
			FbxError(path, "it merges skinned meshes with a static mesh under no joint (" + std::string(node.name.data,
				node.name.length) + "); place the model's parts instead of the whole file");
		}

		SkinVertex ReadSkin(const ufbx_mesh& mesh, const MeshSkin& skin, std::uint32_t corner,
			std::vector<SkinInfluence>& influences, std::size_t& unweighted)
		{
			if (skin.RigidEntry)
				return { { static_cast<std::uint8_t>(*skin.RigidEntry) }, { 255 } };
			influences.clear();
			const auto vertex = mesh.vertex_indices[corner];
			if (vertex < skin.Skin->vertices.count)
			{
				const auto& weights = skin.Skin->vertices[vertex];
				for (std::uint32_t index = 0; index < weights.num_weights; ++index)
				{
					const auto& weight = skin.Skin->weights[weights.weight_begin + index];
					influences.push_back({ skin.ClusterEntries[weight.cluster_index], static_cast<float>(weight.weight) });
				}
			}
			if (const auto packed = PackSkinWeights(influences))
				return *packed;
			// A vertex no cluster weighs follows the skin's first joint, so it never collapses to the origin.
			++unweighted;
			return { { static_cast<std::uint8_t>(skin.ClusterEntries[0]) }, { 255 } };
		}

		ColorVertex ReadVertex(const ufbx_mesh& mesh, const ufbx_matrix& geometry, const ufbx_matrix& normalMatrix,
			std::uint32_t corner, const std::filesystem::path& path)
		{
			const auto position = ufbx_transform_position(&geometry, ufbx_get_vertex_vec3(&mesh.vertex_position, corner));
			const auto transformed = ufbx_transform_direction(&normalMatrix,
				ufbx_get_vertex_vec3(&mesh.vertex_normal, corner));
			const double length = std::hypot(transformed.x, transformed.y, transformed.z);
			if (!std::isfinite(length) || length == 0)
				FbxError(path, "invalid mesh normal");
			const auto uv = mesh.vertex_uv.exists ? ufbx_get_vertex_vec2(&mesh.vertex_uv, corner) : ufbx_vec2{};
			// White unless the mesh has vertex colors. ufbx_vec4 wraps its fields in an anonymous union.
			ufbx_vec4 color{};
			color.x = color.y = color.z = color.w = 1;
			if (mesh.vertex_color.exists)
				color = ufbx_get_vertex_vec4(&mesh.vertex_color, corner);
			return {
				{ VertexComponent(position.x, path), VertexComponent(position.y, path), VertexComponent(position.z, path) },
				{ ColorComponent(color.x, path), ColorComponent(color.y, path), ColorComponent(color.z, path) },
				{ VertexComponent(transformed.x / length, path), VertexComponent(transformed.y / length, path), VertexComponent(transformed.z / length, path) },
				{ VertexComponent(uv.x, path), VertexComponent(1.0 - uv.y, path) }
			};
		}

		// Unwelded triangle corners, with their influences when the decode is skinned.
		struct Corners
		{
			std::vector<ColorVertex> Vertices;
			std::vector<SkinVertex> Skin;
			// Where each version begins: the full mesh at 0, then its LODs.
			std::vector<std::size_t> Starts;
		};

		// Appends a node's mesh, transformed by `geometry` (to the model or to the node's own space).
		void AppendMesh(const ufbx_node& node, const ufbx_matrix& geometry, const MeshSkin& skin, Corners& corners,
			std::size_t& triangles, const std::filesystem::path& path)
		{
			const auto& mesh = *node.mesh;
			const auto name = std::string(node.name.data, node.name.length);
			if (mesh.blend_deformers.count != 0 || mesh.cache_deformers.count != 0)
				Log(LogLevel::Warning, PathToUtf8(path) + ": mesh " + name + " has blend shapes or a vertex cache, which "
					"Raven does not import yet; it draws its base shape");
			triangles += mesh.num_triangles;
			if (!mesh.vertex_position.exists || mesh.num_triangles == 0 || triangles > MaxModelTriangles)
				FbxError(path, "mesh is empty or exceeds the triangle limit");
			const auto determinant = ufbx_matrix_determinant(&geometry);
			if (!std::isfinite(determinant) || determinant == 0)
				FbxError(path, "mesh transform is singular or non-finite");
			const auto normalMatrix = ufbx_matrix_for_normals(&geometry);
			corners.Vertices.reserve(corners.Vertices.size() + mesh.num_triangles * 3);
			std::vector<std::uint32_t> faceIndices(mesh.max_face_triangles * 3);
			std::vector<SkinInfluence> influences;
			std::size_t unweighted = 0;
			for (const auto face : mesh.faces)
			{
				if (face.num_indices < 3)
					continue;
				const auto count = ufbx_triangulate_face(faceIndices.data(), faceIndices.size(), &mesh, face);
				if (count != face.num_indices - 2)
					FbxError(path, "cannot triangulate polygon");
				for (std::size_t index = 0; index < count * 3; index += 3)
				{
					if (determinant < 0)
						std::swap(faceIndices[index + 1], faceIndices[index + 2]);
					for (std::size_t corner = 0; corner < 3; ++corner)
					{
						corners.Vertices.push_back(ReadVertex(mesh, geometry, normalMatrix, faceIndices[index + corner], path));
						if (skin.IsSkinned())
							corners.Skin.push_back(ReadSkin(mesh, skin, faceIndices[index + corner], influences, unweighted));
					}
				}
			}
			if (unweighted != 0)
				Log(LogLevel::Warning, PathToUtf8(path) + ": mesh " + name + " has " + std::to_string(unweighted) +
					" vertex corners no joint weighs; they follow the skin's first joint");
		}

		// MikkTSpace tangents on the unwelded triangles (docs/VisualQualityDesign.md, T7), then complete vertex tuples,
		// influences included, merged while preserving normal, UV, color, tangent and weight seams.
		ModelMesh Weld(Corners corners, std::vector<SkinJoint> palette, const std::filesystem::path& path)
		{
			ModelMesh result;
			result.Vertices = std::move(corners.Vertices);
			result.Skin = std::move(corners.Skin);
			// Each version's own: a LOD shares edges with the full mesh.
			for (std::size_t version = 0; version < corners.Starts.size(); ++version)
			{
				const auto end = version + 1 < corners.Starts.size() ? corners.Starts[version + 1] : result.Vertices.size();
				GenerateTangents(std::span(result.Vertices).subspan(corners.Starts[version], end - corners.Starts[version]));
			}
			ufbx_error error{};
			const ufbx_vertex_stream streams[] = {
				{ result.Vertices.data(), result.Vertices.size(), sizeof(ColorVertex) },
				{ result.Skin.data(), result.Skin.size(), sizeof(SkinVertex) } };
			std::vector<std::uint32_t> indices(result.Vertices.size());
			const ufbx_allocator_opts allocator{ .memory_limit = MaxParserBytes };
			const auto unique = ufbx_generate_indices(streams, result.Skin.empty() ? 1 : 2, indices.data(), indices.size(),
				&allocator, &error);
			// 32-bit indices (R6): the triangle limit bounds the vertex count well below the index range.
			if (unique == 0)
				FbxError(path, "cannot index mesh");
			result.Vertices.resize(unique);
			if (!result.Skin.empty())
			{
				result.Skin.resize(unique);
				result.Palette = std::move(palette);
			}
			SplitLods(result, indices, corners.Starts);
			return result;
		}

		// Appends the parts in full, then once for each LOD any of them has, placed in the model or left in their nodes' own
		// space. Joints are given when the decode is skinned.
		void AppendVersions(std::span<const NodeVersions> parts, const Joints* joints, bool modelSpace, SkinPaletteBuilder& palette,
			Corners& corners, const std::filesystem::path& path)
		{
			auto lods = LodNumbers(parts);
			lods.insert(lods.begin(), 0);
			std::size_t triangles = 0;
			for (const auto lod : lods)
			{
				corners.Starts.push_back(corners.Vertices.size());
				for (const auto& part : parts)
				{
					const auto& place = *part.Full;
					const auto& node = *part.At(lod);
					if (HasSkin(*node.mesh) != HasSkin(*place.mesh))
						FbxError(path, "mesh \"" + std::string(node.name.data, node.name.length) + "\" and its full mesh must both "
							"have a skin, or neither");
					// A LOD takes its full mesh's place, wherever the file lays it out.
					const auto geometry = !modelSpace ? node.geometry_to_node : &node == &place ? node.geometry_to_world :
						ufbx_matrix_mul(&place.node_to_world, &node.geometry_to_node);
					const auto skin = joints ? BindMesh(node, place, geometry, *joints, palette, path) : MeshSkin{};
					AppendMesh(node, geometry, skin, corners, triangles, path);
				}
			}
			if (triangles == 0)
				FbxError(path, "expected a mesh object");
		}

		// Every mesh of the file merged in model space; skinned when any of them is.
		ModelMesh DecodeWholeFile(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			auto scene = LoadScene(bytes, path, {});
			// Skins bind in part space (LoadOptions), so a skinned file merges in it.
			const bool skinned = std::any_of(scene->nodes.begin(), scene->nodes.end(),
				[](const ufbx_node* node) { return node->mesh && HasSkin(*node->mesh); });
			if (skinned)
				scene = LoadScene(bytes, path, { .PartSpace = true });
			std::optional<Joints> joints;
			if (skinned)
				joints = FindJoints(*scene, path);
			const auto named = NameNodes(*scene);
			const auto links = LinkNodes(named, path);
			std::unordered_map<const ufbx_node*, std::size_t> entries;
			for (std::size_t index = 0; index < named.size(); ++index)
				entries.emplace(named[index].Node, index);
			std::vector<NodeVersions> parts;
			for (const auto* node : scene->nodes)
				if (const auto entry = entries.find(node); node->mesh && entry != entries.end() && links[entry->second].Full < 0)
					parts.push_back(VersionsOf(entry->second, named, links));
			Corners corners;
			SkinPaletteBuilder palette;
			AppendVersions(parts, joints ? &*joints : nullptr, true, palette, corners, path);
			auto used = palette.Take(corners.Skin);
			return Weld(std::move(corners), std::move(used), path);
		}

		// An animation stack of the file with its clip name (NameClips).
		struct NamedStack
		{
			const ufbx_anim_stack* Stack = nullptr;
			std::string Name;
		};

		std::vector<NamedStack> NameStacks(const ufbx_scene& scene)
		{
			std::vector<std::string> names;
			for (const auto* stack : scene.anim_stacks)
				names.emplace_back(stack->name.data, stack->name.length);
			names = NameClips(names);
			std::vector<NamedStack> result;
			for (std::size_t index = 0; index < names.size(); ++index)
				result.push_back({ scene.anim_stacks[index], std::move(names[index]) });
			return result;
		}
	}

	ModelMesh DecodeFbxMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part)
	{
		if (part.empty())
			return DecodeWholeFile(bytes, path);
		const auto scene = LoadScene(bytes, path, { .PartSpace = true });
		const auto nodes = NameNodes(*scene);
		const auto links = LinkNodes(nodes, path);
		// A LOD is no part of its own.
		const auto found = std::find_if(nodes.begin(), nodes.end(), [&](const NamedNode& node)
		{
			return node.Path == part && node.Node->mesh && links[static_cast<std::size_t>(&node - nodes.data())].Full < 0;
		});
		if (found == nodes.end())
			FbxError(path, "the file has no part \"" + std::string(part) + "\"; if it was renamed, repair its ID with "
				"RavenSceneTool rename-part");
		// A part draws in its node's own space; a skinned part's palette maps from there to its joints.
		std::optional<Joints> joints;
		if (HasSkin(*found->Node->mesh))
			joints = FindJoints(*scene, path);
		const auto versions = VersionsOf(static_cast<std::size_t>(found - nodes.begin()), nodes, links);
		Corners corners;
		SkinPaletteBuilder palette;
		AppendVersions({ &versions, 1 }, joints ? &*joints : nullptr, false, palette, corners, path);
		auto entries = palette.Take(corners.Skin);
		return Weld(std::move(corners), std::move(entries), path);
	}

	std::vector<ModelFileNode> ReadFbxNodes(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto scene = LoadScene(bytes, path, { .PartSpace = true, .Geometry = false });
		const auto named = NameNodes(*scene);
		const auto links = LinkNodes(named, path);
		const auto isPart = [&](std::size_t index) { return named[index].Node->mesh && links[index].Full < 0; };
		// Keep the nodes on the way to a part: a parent is kept when any descendant is.
		std::vector<bool> keep(named.size(), false);
		// Children follow their parents in the list, so walking it backwards sees every child first.
		for (std::size_t index = named.size(); index-- > 0;)
		{
			if (isPart(index))
				keep[index] = true;
			if (keep[index] && named[index].Parent >= 0)
				keep[static_cast<std::size_t>(named[index].Parent)] = true;
		}
		std::vector<std::int32_t> remap(named.size(), -1);
		std::vector<ModelFileNode> result;
		for (std::size_t index = 0; index < named.size(); ++index)
		{
			if (!keep[index])
				continue;
			const auto& node = *named[index].Node;
			const auto pose = ToPose(ufbx_matrix_to_transform(&node.node_to_parent), path, "node " + named[index].Path);
			ModelFileNode entry;
			entry.Path = named[index].Path;
			entry.Name = std::string(node.name.data, node.name.length);
			entry.Parent = named[index].Parent >= 0 ? remap[static_cast<std::size_t>(named[index].Parent)] : -1;
			entry.Position = pose.Position;
			entry.Rotation = pose.Rotation;
			entry.Scale = pose.Scale;
			entry.Mesh = isPart(index);
			remap[index] = static_cast<std::int32_t>(result.size());
			result.push_back(std::move(entry));
		}
		return result;
	}

	std::vector<std::string> ListFbxParts(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto scene = LoadScene(bytes, path, { .PartSpace = true, .Geometry = false });
		std::vector<std::string> result;
		const auto named = NameNodes(*scene);
		const auto links = LinkNodes(named, path, true);
		for (std::size_t index = 0; index < named.size(); ++index)
			if (named[index].Node->mesh && links[index].Full < 0)
				result.push_back(named[index].Path);
		return result;
	}

	ModelSkeleton ReadFbxSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto scene = LoadScene(bytes, path, { .PartSpace = true, .Geometry = false });
		const auto joints = FindJoints(*scene, path);
		ModelSkeleton result;
		for (const auto index : joints.Nodes)
		{
			const auto& named = joints.Named[index];
			const auto& node = *named.Node;
			ModelJoint joint;
			joint.Name = std::string(node.name.data, node.name.length);
			joint.Path = named.Path;
			// Every ancestor of a joint is a joint (FindJoints).
			joint.Parent = named.Parent >= 0
				? static_cast<std::int32_t>(joints.Index.at(joints.Named[static_cast<std::size_t>(named.Parent)].Node)) : -1;
			joint.Rest = ToPose(node.local_transform, path, "joint " + named.Path);
			if (node.inherit_mode != UFBX_INHERIT_MODE_NORMAL)
				Log(LogLevel::Warning, PathToUtf8(path) + ": joint " + named.Path + " does not inherit its parent's scale "
					"(segment scale compensation); Raven composes whole transforms, so a scaled parent scales it");
			result.Joints.push_back(std::move(joint));
		}
		return result;
	}

	std::vector<std::string> ListFbxClips(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto scene = LoadScene(bytes, path, { .PartSpace = true, .Geometry = false, .Animation = true });
		std::vector<std::string> result;
		for (auto& stack : NameStacks(*scene))
			result.push_back(std::move(stack.Name));
		return result;
	}

	ModelClip DecodeFbxClip(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view name)
	{
		const auto scene = LoadScene(bytes, path, { .PartSpace = true, .Geometry = false, .Animation = true });
		const auto stacks = NameStacks(*scene);
		const auto found = std::find_if(stacks.begin(), stacks.end(), [&](const NamedStack& stack) { return stack.Name == name; });
		if (found == stacks.end())
			FbxError(path, "the file has no animation \"" + std::string(name) + "\"");
		const auto& stack = *found->Stack;
		const double duration = stack.time_end - stack.time_begin;
		if (!std::isfinite(duration) || duration < 0.0 || duration > MaxAnimationSeconds)
			FbxError(path, "animation " + found->Name + " is longer than " + std::to_string(static_cast<int>(MaxAnimationSeconds)) +
				" seconds or has no valid time range");
		const auto joints = FindJoints(*scene, path);
		ModelClip clip;
		clip.Name = found->Name;
		for (const auto index : joints.Nodes)
			clip.Joints.push_back(joints.Named[index].Path);
		clip.Duration = static_cast<float>(duration);
		clip.FrameCount = ClipFrameCount(duration);
		clip.Poses.reserve(static_cast<std::size_t>(clip.FrameCount) * joints.Nodes.size());
		for (std::uint32_t frame = 0; frame < clip.FrameCount; ++frame)
		{
			const double time = stack.time_begin + ClipFrameTime(frame, clip.FrameCount, duration);
			for (const auto index : joints.Nodes)
				clip.Poses.push_back(ToPose(ufbx_evaluate_transform(stack.anim, joints.Named[index].Node, time), path,
					"joint " + joints.Named[index].Path + " in animation " + found->Name));
		}
		return clip;
	}
}
