#include "Assets/GltfModel.hpp"

#include "Assets/MeshTangents.hpp"
#include "Assets/ModelLods.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>

// The one cgltf implementation (cmake/RavenCgltf.cmake). Raven reads every file itself.
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

namespace Raven
{
	namespace
	{
		[[noreturn]] void GltfError(const std::filesystem::path& path, const std::string& reason)
		{
			throw std::runtime_error("Cannot load glTF model " + PathToUtf8(path) + ": " + reason);
		}

		cgltf_result ReadFile(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size,
			void** data)
		{
			try
			{
				const auto bytes = Files::ReadBinary(PathFromUtf8(path), MaxModelBufferBytes);
				void* copy = std::malloc(std::max<std::size_t>(bytes.size(), 1));
				if (!copy)
					return cgltf_result_out_of_memory;
				if (!bytes.empty())
					std::memcpy(copy, bytes.data(), bytes.size());
				*size = bytes.size();
				*data = copy;
				return cgltf_result_success;
			}
			catch (...)
			{
				return cgltf_result_file_not_found;
			}
		}

		void ReleaseFile(const cgltf_memory_options*, const cgltf_file_options*, void* data)
		{
			std::free(data);
		}

		struct DataDeleter
		{
			void operator()(cgltf_data* data) const noexcept { cgltf_free(data); }
		};
		using Document = std::unique_ptr<cgltf_data, DataDeleter>;

		// The document alone, without its buffers.
		Document Parse(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			cgltf_options options{};
			cgltf_data* raw = nullptr;
			if (cgltf_parse(&options, bytes.data(), bytes.size(), &raw) != cgltf_result_success)
				GltfError(path, "not a valid glTF 2.0 file");
			return Document(raw);
		}

		// Parses, loads the buffers (external files beside the model, embedded or data URIs) and validates.
		Document Load(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			cgltf_options options{};
			options.file.read = ReadFile;
			options.file.release = ReleaseFile;
			auto document = Parse(bytes, path);
			const auto utf8 = PathToUtf8(path);
			if (cgltf_load_buffers(&options, document.get(), utf8.c_str()) != cgltf_result_success)
				GltfError(path, "a buffer it references cannot be read");
			if (cgltf_validate(document.get()) != cgltf_result_success)
				GltfError(path, "its data is inconsistent (cgltf_validate)");
			return document;
		}

		// glTF's axes to the engine's, which are Blender's (docs/CoordinateSystem.md): Blender writes glTF as (x, z, -y), so
		// engine (x, y, z) = glTF (x, -z, y), and a model's front (glTF +Z) faces the engine's -Y, as Blender's and an FBX
		// model's do. A rotation C, one row per engine axis: the glTF axis it reads and its sign.
		constexpr int EngineAxis[3] = { 0, 2, 1 };
		constexpr float EngineSign[3] = { 1.0f, -1.0f, 1.0f };

		Vec3 ToEngine(float x, float y, float z)
		{
			const float source[3] = { x, y, z };
			return { EngineSign[0] * source[EngineAxis[0]], EngineSign[1] * source[EngineAxis[1]],
				EngineSign[2] * source[EngineAxis[2]] };
		}

		using Matrix = std::array<double, 16>;

		// glTF's column-major 4x4 matrix, re-expressed in the engine's axes: C * M * C^T.
		Matrix EngineMatrix(const cgltf_float* m)
		{
			Matrix result{};
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
				{
					const int sourceRow = row < 3 ? EngineAxis[row] : 3;
					const int sourceColumn = column < 3 ? EngineAxis[column] : 3;
					const double rowSign = row < 3 ? EngineSign[row] : 1.0;
					const double columnSign = column < 3 ? EngineSign[column] : 1.0;
					result[column * 4 + row] = rowSign * columnSign * m[sourceColumn * 4 + sourceRow];
				}
			return result;
		}

		Matrix Multiply(const Matrix& a, const Matrix& b)
		{
			Matrix result{};
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
				{
					double sum = 0.0;
					for (int k = 0; k < 4; ++k)
						sum += a[k * 4 + row] * b[column * 4 + k];
					result[column * 4 + row] = sum;
				}
			return result;
		}

		Matrix Identity()
		{
			Matrix result{};
			result[0] = result[5] = result[10] = result[15] = 1.0;
			return result;
		}

		Matrix LocalMatrix(const cgltf_node& node)
		{
			cgltf_float local[16];
			cgltf_node_transform_local(&node, local);
			return EngineMatrix(local);
		}

		// What a part draws: a node's mesh or, of a mesh of several primitives, one of them.
		struct DrawnPrimitive
		{
			const cgltf_node* Node = nullptr;
			std::size_t Primitive = 0;

			const cgltf_primitive& Get() const noexcept { return Node->mesh->primitives[Primitive]; }
		};

		// One part of the file, with its LODs (docs/CrowdsDesign.md, CR2).
		struct Part
		{
			std::string Path;
			PartVersions<DrawnPrimitive> Versions;
			// Its node in Scene::Nodes, the group of a mesh of several primitives.
			std::size_t Entry = 0;
			// As ModelFileNode::Material.
			std::int32_t Material = -1;
			// The node's transform up to the model root, in the engine's axes.
			Matrix World = Identity();
		};

		struct Scene
		{
			std::vector<ModelFileNode> Nodes;
			// Per entry of Nodes: its glTF node and its transform up to the model root; null for the "Primitive<n>"
			// entries a multi-primitive node gets.
			std::vector<const cgltf_node*> Sources;
			std::vector<Matrix> Worlds;
			std::vector<Part> Parts;
			// Per entry of Nodes: it holds only LODs, which their full meshes draw.
			std::vector<bool> OnlyLods;
			// Names of LODs that match nothing.
			std::vector<std::string> Problems;
		};

		std::string NodeName(const cgltf_data& data, const cgltf_node& node)
		{
			if (node.name && *node.name)
				return node.name;
			return "Node" + std::to_string(&node - data.nodes);
		}

		void Decompose(const Matrix& m, ModelFileNode& node)
		{
			node.Position = { static_cast<float>(m[12]), static_cast<float>(m[13]), static_cast<float>(m[14]) };
			double scale[3];
			for (int column = 0; column < 3; ++column)
				scale[column] = std::sqrt(m[column * 4] * m[column * 4] + m[column * 4 + 1] * m[column * 4 + 1] +
					m[column * 4 + 2] * m[column * 4 + 2]);
			// A mirroring transform keeps its sign on X.
			const double determinant = m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) +
				m[8] * (m[1] * m[6] - m[5] * m[2]);
			if (determinant < 0.0)
				scale[0] = -scale[0];
			node.Scale = { static_cast<float>(scale[0]), static_cast<float>(scale[1]), static_cast<float>(scale[2]) };
			double r[9];
			for (int column = 0; column < 3; ++column)
				for (int row = 0; row < 3; ++row)
					r[column * 3 + row] = scale[column] != 0.0 ? m[column * 4 + row] / scale[column] : (row == column ? 1.0 : 0.0);
			// Rotation matrix (column-major) to quaternion.
			const double trace = r[0] + r[4] + r[8];
			double x, y, z, w;
			if (trace > 0.0)
			{
				const double s = std::sqrt(trace + 1.0) * 2.0;
				w = 0.25 * s;
				x = (r[5] - r[7]) / s;
				y = (r[6] - r[2]) / s;
				z = (r[1] - r[3]) / s;
			}
			else if (r[0] > r[4] && r[0] > r[8])
			{
				const double s = std::sqrt(1.0 + r[0] - r[4] - r[8]) * 2.0;
				w = (r[5] - r[7]) / s;
				x = 0.25 * s;
				y = (r[3] + r[1]) / s;
				z = (r[6] + r[2]) / s;
			}
			else if (r[4] > r[8])
			{
				const double s = std::sqrt(1.0 + r[4] - r[0] - r[8]) * 2.0;
				w = (r[6] - r[2]) / s;
				x = (r[3] + r[1]) / s;
				y = 0.25 * s;
				z = (r[7] + r[5]) / s;
			}
			else
			{
				const double s = std::sqrt(1.0 + r[8] - r[0] - r[4]) * 2.0;
				w = (r[1] - r[3]) / s;
				x = (r[6] + r[2]) / s;
				y = (r[7] + r[5]) / s;
				z = 0.25 * s;
			}
			node.Rotation = { static_cast<float>(x), static_cast<float>(y), static_cast<float>(z), static_cast<float>(w) };
		}

		// Moves the file's LODs from the parts they are listed as to their full meshes' parts.
		void AttachLods(Scene& scene)
		{
			std::vector<LodNode> nodes;
			for (std::size_t index = 0; index < scene.Nodes.size(); ++index)
				nodes.push_back({ scene.Nodes[index].Name, scene.Nodes[index].Parent,
					scene.Sources[index] && scene.Sources[index]->mesh });
			const auto links = LinkLods(nodes, scene.Problems);
			auto parts = std::move(scene.Parts);
			scene.Parts.clear();
			for (auto& part : parts)
				if (links[part.Entry].Full < 0)
					scene.Parts.push_back(std::move(part));
			// Meshes of several primitives match them by material, the second of one to the second.
			std::map<std::pair<std::size_t, std::int32_t>, std::size_t> seen;
			for (const auto& part : parts)
			{
				const auto link = links[part.Entry];
				if (link.Full < 0)
					continue;
				const auto full = static_cast<std::size_t>(link.Full);
				const bool single = part.Versions.Full.Node->mesh->primitives_count == 1 &&
					scene.Sources[full]->mesh->primitives_count == 1;
				auto skip = single ? 0 : seen[{ part.Entry, part.Material }]++;
				const auto found = std::find_if(scene.Parts.begin(), scene.Parts.end(), [&](const Part& other)
				{
					return other.Entry == full && (single || other.Material == part.Material) && skip-- == 0;
				});
				if (found != scene.Parts.end())
					found->Versions.Simpler.push_back({ link.Lod, part.Versions.Full });
				else
					scene.Problems.push_back("mesh \"" + scene.Nodes[part.Entry].Name + "\" uses a material its full mesh does "
						"not; that piece is left out");
			}
			for (auto& part : scene.Parts)
				std::stable_sort(part.Versions.Simpler.begin(), part.Versions.Simpler.end(),
					[](const auto& left, const auto& right) { return left.Lod < right.Lod; });
			// Children follow their parents, so walking backwards sees every child first.
			scene.OnlyLods.assign(scene.Nodes.size(), false);
			std::vector<std::size_t> kept(scene.Nodes.size(), 0);
			std::vector<std::size_t> dropped(scene.Nodes.size(), 0);
			for (std::size_t index = scene.Nodes.size(); index-- > 0;)
			{
				auto& node = scene.Nodes[index];
				const bool primitive = !scene.Sources[index];
				const bool lod = links[primitive ? static_cast<std::size_t>(node.Parent) : index].Full >= 0;
				if (lod)
					node.Mesh = false;
				// A group of LODs alone goes with them.
				const bool drop = kept[index] == 0 && (lod || (links[index].Lod != 0 && dropped[index] != 0));
				scene.OnlyLods[index] = drop;
				if (node.Parent >= 0)
					++(drop ? dropped : kept)[static_cast<std::size_t>(node.Parent)];
			}
		}

		// The default scene's nodes, parents first, with unique name paths, and its parts. Skeletons and clips read
		// files without meshes too (an animation exported on its own).
		Scene Walk(const cgltf_data& data, const std::filesystem::path& path, bool requireMesh = true)
		{
			Scene scene;
			const cgltf_scene* root = data.scene ? data.scene : data.scenes_count != 0 ? &data.scenes[0] : nullptr;
			if (!root)
				GltfError(path, "it has no scene");
			std::set<std::string> taken;
			const auto unique = [&taken](std::string name)
			{
				auto candidate = name;
				for (int index = 2; !taken.insert(candidate).second; ++index)
					candidate = name + "." + std::to_string(index);
				return candidate;
			};
			struct Pending
			{
				const cgltf_node* Node;
				std::int32_t Parent;
				Matrix ParentWorld;
			};
			std::vector<Pending> stack;
			for (std::size_t index = root->nodes_count; index-- > 0;)
				stack.push_back({ root->nodes[index], -1, Identity() });
			while (!stack.empty())
			{
				const auto pending = stack.back();
				stack.pop_back();
				const auto& node = *pending.Node;
				ModelFileNode entry;
				entry.Name = NodeName(data, node);
				const auto parentPath = pending.Parent < 0 ? std::string() : scene.Nodes[static_cast<std::size_t>(pending.Parent)].Path + "/";
				entry.Path = unique(parentPath + entry.Name);
				entry.Parent = pending.Parent;
				const auto local = LocalMatrix(node);
				Decompose(local, entry);
				const auto world = Multiply(pending.ParentWorld, local);
				const auto self = static_cast<std::int32_t>(scene.Nodes.size());
				if (node.mesh && node.mesh->primitives_count != 0)
				{
					for (std::size_t primitive = 0; primitive < node.mesh->primitives_count; ++primitive)
						if (node.mesh->primitives[primitive].has_draco_mesh_compression)
							GltfError(path, "it uses Draco mesh compression, which Raven does not read");
					if (node.mesh->primitives_count == 1)
					{
						entry.Mesh = true;
						const auto* material = node.mesh->primitives[0].material;
						entry.Material = material ? static_cast<std::int32_t>(material - data.materials) : -1;
						scene.Parts.push_back({ entry.Path, { { &node, 0 }, {} }, static_cast<std::size_t>(self), entry.Material, world });
						scene.Nodes.push_back(std::move(entry));
						scene.Sources.push_back(&node);
						scene.Worlds.push_back(world);
					}
					else
					{
						const auto nodePath = entry.Path;
						scene.Nodes.push_back(std::move(entry));
						scene.Sources.push_back(&node);
						scene.Worlds.push_back(world);
						for (std::size_t primitive = 0; primitive < node.mesh->primitives_count; ++primitive)
						{
							ModelFileNode child;
							child.Name = "Primitive" + std::to_string(primitive);
							child.Path = unique(nodePath + "/" + child.Name);
							child.Parent = self;
							child.Mesh = true;
							const auto* material = node.mesh->primitives[primitive].material;
							child.Material = material ? static_cast<std::int32_t>(material - data.materials) : -1;
							scene.Parts.push_back({ child.Path, { { &node, primitive }, {} }, static_cast<std::size_t>(self),
								child.Material, world });
							scene.Nodes.push_back(std::move(child));
							scene.Sources.push_back(nullptr);
							scene.Worlds.push_back(world);
						}
					}
				}
				else
				{
					scene.Nodes.push_back(std::move(entry));
					scene.Sources.push_back(&node);
					scene.Worlds.push_back(world);
				}
				for (std::size_t child = node.children_count; child-- > 0;)
					stack.push_back({ node.children[child], self, world });
			}
			if (requireMesh && scene.Parts.empty())
				GltfError(path, "it has no mesh");
			AttachLods(scene);
			return scene;
		}

		const cgltf_accessor* Attribute(const cgltf_primitive& primitive, cgltf_attribute_type type, cgltf_int set = 0)
		{
			for (std::size_t index = 0; index < primitive.attributes_count; ++index)
				if (primitive.attributes[index].type == type && primitive.attributes[index].index == set)
					return primitive.attributes[index].data;
			return nullptr;
		}

		float Finite(float value, const std::filesystem::path& path)
		{
			if (!std::isfinite(value))
				GltfError(path, "a vertex value is not finite");
			return value;
		}

		// An affine matrix's inverse: bind matrices and node transforms are affine.
		Matrix InverseAffine(const Matrix& m, const std::filesystem::path& path)
		{
			const double a = m[0], b = m[4], c = m[8];
			const double d = m[1], e = m[5], f = m[9];
			const double g = m[2], h = m[6], i = m[10];
			const double determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
			if (!std::isfinite(determinant) || determinant == 0.0)
				GltfError(path, "a node or bind matrix is singular or not finite");
			// The inverse's rows: the adjugate over the determinant.
			const double inverse[3][3] = {
				{ (e * i - f * h) / determinant, -(b * i - c * h) / determinant, (b * f - c * e) / determinant },
				{ -(d * i - f * g) / determinant, (a * i - c * g) / determinant, -(a * f - c * d) / determinant },
				{ (d * h - e * g) / determinant, -(a * h - b * g) / determinant, (a * e - b * d) / determinant } };
			Matrix result{};
			for (int row = 0; row < 3; ++row)
			{
				for (int column = 0; column < 3; ++column)
					result[column * 4 + row] = inverse[row][column];
				result[12 + row] = -(inverse[row][0] * m[12] + inverse[row][1] * m[13] + inverse[row][2] * m[14]);
			}
			result[15] = 1.0;
			return result;
		}

		Mat4 ToMat4(const Matrix& matrix, const std::filesystem::path& path)
		{
			Mat4 result;
			for (std::size_t column = 0; column < 4; ++column)
				for (std::size_t row = 0; row < 4; ++row)
				{
					const double value = matrix[column * 4 + row];
					if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
						GltfError(path, "a bind matrix is not finite");
					result(row, column) = static_cast<float>(value);
				}
			return result;
		}

		// The file's joints (docs/SkeletalAnimationDesign.md, A1): every skin's joints and their ancestors, in Walk's
		// order. Joint i of the skeleton, of every palette and of every clip is Nodes[i], an entry of the Scene.
		struct Joints
		{
			std::vector<std::size_t> Nodes;
			std::unordered_map<const cgltf_node*, std::uint32_t> Index;
		};

		Joints FindJoints(const cgltf_data& data, const Scene& scene, const std::filesystem::path& path)
		{
			std::unordered_map<const cgltf_node*, std::size_t> walked;
			for (std::size_t index = 0; index < scene.Sources.size(); ++index)
				if (scene.Sources[index])
					walked.emplace(scene.Sources[index], index);
			std::vector<bool> joint(scene.Nodes.size(), false);
			for (std::size_t skin = 0; skin < data.skins_count; ++skin)
				for (std::size_t index = 0; index < data.skins[skin].joints_count; ++index)
				{
					const auto found = walked.find(data.skins[skin].joints[index]);
					if (found == walked.end())
						GltfError(path, "a skin's joint is not in the scene");
					joint[found->second] = true;
				}
			// Parents come first in Walk's list, so walking it backwards reaches every ancestor.
			for (std::size_t index = scene.Nodes.size(); index-- > 0;)
				if (joint[index] && scene.Nodes[index].Parent >= 0)
					joint[static_cast<std::size_t>(scene.Nodes[index].Parent)] = true;
			Joints result;
			for (std::size_t index = 0; index < scene.Nodes.size(); ++index)
				if (joint[index])
				{
					result.Index.emplace(scene.Sources[index], static_cast<std::uint32_t>(result.Nodes.size()));
					result.Nodes.push_back(index);
				}
			if (result.Nodes.size() > MaxSkeletonJoints)
				GltfError(path, "its skeleton has " + std::to_string(result.Nodes.size()) + " joints; at most " +
					std::to_string(MaxSkeletonJoints) + " are supported");
			return result;
		}

		// How one primitive's vertices name palette entries (T4): per joint of its node's skin, or one joint the
		// whole primitive follows (a static node under a joint, in a merge with skinned nodes). Neither when static.
		struct PrimitiveSkin
		{
			std::vector<std::uint32_t> JointEntries;
			std::optional<std::uint32_t> RigidEntry;

			bool IsSkinned() const noexcept
			{
				return !JointEntries.empty() || RigidEntry;
			}
		};

		bool HasSkin(const cgltf_node& node) noexcept
		{
			return node.skin && node.skin->joints_count != 0;
		}

		// `transform` maps the primitive's vertices (in the engine's axes) to the space the decode stores them in, so
		// each inverse bind matrix becomes one from stored vertices to its joint. `place` is the node whose place it takes:
		// its own, or for a LOD the full mesh's.
		PrimitiveSkin BindPrimitive(const cgltf_node& node, const cgltf_node& place, const Matrix& transform, const Scene& scene, const Joints& joints,
			SkinPaletteBuilder& palette, const std::filesystem::path& path)
		{
			PrimitiveSkin result;
			const auto toStored = InverseAffine(transform, path);
			if (HasSkin(node))
			{
				const auto& skin = *node.skin;
				for (std::size_t joint = 0; joint < skin.joints_count; ++joint)
				{
					cgltf_float inverseBind[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
					if (skin.inverse_bind_matrices && !cgltf_accessor_read_float(skin.inverse_bind_matrices, joint, inverseBind, 16))
						GltfError(path, "a skin's inverse bind matrix cannot be read");
					const auto stored = Multiply(EngineMatrix(inverseBind), toStored);
					const auto index = joints.Index.at(skin.joints[joint]);
					result.JointEntries.push_back(palette.Add(index, scene.Nodes[joints.Nodes[index]].Path, ToMat4(stored, path),
						path));
				}
				return result;
			}
			// A static node in a skinned merge follows its nearest joint, as it would as that joint's child.
			for (const auto* parent = &place; parent; parent = parent->parent)
				if (const auto joint = joints.Index.find(parent); joint != joints.Index.end())
				{
					const auto inverseBind = InverseAffine(scene.Worlds[joints.Nodes[joint->second]], path);
					result.RigidEntry = palette.Add(joint->second, scene.Nodes[joints.Nodes[joint->second]].Path,
						ToMat4(inverseBind, path), path);
					return result;
				}
			GltfError(path, "it merges skinned meshes with a static mesh under no joint; place the model's parts instead "
				"of the whole file");
		}

		// One vertex's influences from JOINTS_0/WEIGHTS_0 and, when present, JOINTS_1/WEIGHTS_1.
		SkinVertex ReadSkin(const cgltf_primitive& primitive, const PrimitiveSkin& skin, std::size_t vertex,
			std::vector<SkinInfluence>& influences, std::size_t& unweighted, const std::filesystem::path& path)
		{
			if (skin.RigidEntry)
				return { { static_cast<std::uint8_t>(*skin.RigidEntry) }, { 255 } };
			influences.clear();
			for (cgltf_int set = 0; set < 2; ++set)
			{
				const auto* joints = Attribute(primitive, cgltf_attribute_type_joints, set);
				const auto* weights = Attribute(primitive, cgltf_attribute_type_weights, set);
				if (!joints || !weights)
					continue;
				cgltf_uint joint[4] = {};
				cgltf_float weight[4] = {};
				if (!cgltf_accessor_read_uint(joints, vertex, joint, 4) || !cgltf_accessor_read_float(weights, vertex, weight, 4))
					GltfError(path, "a vertex's joints or weights cannot be read");
				for (int index = 0; index < 4; ++index)
				{
					if (!(weight[index] > 0.0f))
						continue;
					if (joint[index] >= skin.JointEntries.size())
						GltfError(path, "a vertex names a joint its skin does not have");
					influences.push_back({ skin.JointEntries[joint[index]], weight[index] });
				}
			}
			if (const auto packed = PackSkinWeights(influences))
				return *packed;
			// A vertex no joint weighs follows the skin's first joint, so it never collapses to the origin.
			++unweighted;
			return { { static_cast<std::uint8_t>(skin.JointEntries[0]) }, { 255 } };
		}

		// Unwelded triangle corners, with their influences when the decode is skinned.
		struct Corners
		{
			std::vector<ColorVertex> Vertices;
			std::vector<SkinVertex> Skin;
			// Where each version begins: the full mesh at 0, then its LODs.
			std::vector<std::size_t> Starts;
		};

		// Appends one primitive as unwelded triangles in the space `transform` maps to, and reports whether
		// it brought tangents for every vertex.
		bool AppendPrimitive(const cgltf_primitive& primitive, const Matrix& transform, const PrimitiveSkin& skin,
			Corners& corners, std::size_t& triangles, const std::filesystem::path& path)
		{
			if (primitive.type != cgltf_primitive_type_triangles)
				GltfError(path, "only triangle meshes are supported");
			const auto* positions = Attribute(primitive, cgltf_attribute_type_position);
			if (!positions || positions->count == 0)
				GltfError(path, "a primitive has no positions");
			if (!skin.JointEntries.empty() && !Attribute(primitive, cgltf_attribute_type_joints))
				GltfError(path, "a skinned primitive has no JOINTS_0");
			const auto* normals = Attribute(primitive, cgltf_attribute_type_normal);
			const auto* uvs = Attribute(primitive, cgltf_attribute_type_texcoord);
			const auto* colors = Attribute(primitive, cgltf_attribute_type_color);
			const auto* tangents = normals ? Attribute(primitive, cgltf_attribute_type_tangent) : nullptr;
			const std::size_t count = primitive.indices ? primitive.indices->count : positions->count;
			if (count % 3 != 0)
				GltfError(path, "a triangle list's index count is not a multiple of 3");
			triangles += count / 3;
			if (triangles > MaxModelTriangles)
				GltfError(path, "the mesh exceeds the triangle limit");

			// Normals take the inverse transpose of the linear part; a mirroring transform flips tangents' W.
			const double a = transform[0], b = transform[4], c = transform[8];
			const double d = transform[1], e = transform[5], f = transform[9];
			const double g = transform[2], h = transform[6], i = transform[10];
			const double determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
			if (!std::isfinite(determinant) || determinant == 0.0)
				GltfError(path, "a node's transform is singular or not finite");
			// The inverse, row by row.
			const double inverse[9] = { (e * i - f * h) / determinant, -(b * i - c * h) / determinant, (b * f - c * e) / determinant,
				-(d * i - f * g) / determinant, (a * i - c * g) / determinant, -(a * f - c * d) / determinant,
				(d * h - e * g) / determinant, -(a * h - b * g) / determinant, (a * e - b * d) / determinant };

			const std::size_t first = corners.Vertices.size();
			corners.Vertices.reserve(first + count);
			std::vector<SkinInfluence> influences;
			std::size_t unweighted = 0;
			for (std::size_t index = 0; index < count; ++index)
			{
				const std::size_t vertex = primitive.indices ? cgltf_accessor_read_index(primitive.indices, index) : index;
				if (vertex >= positions->count)
					GltfError(path, "an index is out of range");
				ColorVertex out;
				cgltf_float value[4] = { 0, 0, 0, 1 };
				cgltf_accessor_read_float(positions, vertex, value, 3);
				const auto p = ToEngine(value[0], value[1], value[2]);
				for (int row = 0; row < 3; ++row)
					out.Position[row] = Finite(static_cast<float>(transform[row] * p.X + transform[4 + row] * p.Y +
						transform[8 + row] * p.Z + transform[12 + row]), path);
				if (normals)
				{
					cgltf_accessor_read_float(normals, vertex, value, 3);
					const auto n = ToEngine(value[0], value[1], value[2]);
					// Rows of the inverse transpose are the columns of the inverse.
					double world[3];
					for (int row = 0; row < 3; ++row)
						world[row] = inverse[row] * n.X + inverse[3 + row] * n.Y + inverse[6 + row] * n.Z;
					const double length = std::sqrt(world[0] * world[0] + world[1] * world[1] + world[2] * world[2]);
					for (int row = 0; row < 3; ++row)
						out.Normal[row] = length > 0.0 ? Finite(static_cast<float>(world[row] / length), path) : (row == 2 ? 1.0f : 0.0f);
				}
				if (uvs)
				{
					cgltf_accessor_read_float(uvs, vertex, value, 2);
					// glTF's UV origin is the top left, as the engine stores it.
					out.UV[0] = Finite(value[0], path);
					out.UV[1] = Finite(value[1], path);
				}
				out.Color[0] = out.Color[1] = out.Color[2] = 1.0f;
				if (colors)
				{
					cgltf_float color[4] = { 1, 1, 1, 1 };
					cgltf_accessor_read_float(colors, vertex, color, cgltf_num_components(colors->type));
					for (int channel = 0; channel < 3; ++channel)
						out.Color[channel] = std::clamp(Finite(color[channel], path), 0.0f, 1.0f);
				}
				if (tangents)
				{
					cgltf_accessor_read_float(tangents, vertex, value, 4);
					const auto t = ToEngine(value[0], value[1], value[2]);
					for (int row = 0; row < 3; ++row)
						out.Tangent[row] = Finite(static_cast<float>(transform[row] * t.X + transform[4 + row] * t.Y +
							transform[8 + row] * t.Z), path);
					out.Tangent[3] = (value[3] < 0.0f ? -1.0f : 1.0f) * (determinant < 0.0 ? -1.0f : 1.0f);
				}
				corners.Vertices.push_back(out);
				if (skin.IsSkinned())
					corners.Skin.push_back(ReadSkin(primitive, skin, vertex, influences, unweighted, path));
			}
			if (unweighted != 0)
				Log(LogLevel::Warning, PathToUtf8(path) + ": " + std::to_string(unweighted) + " vertex corners of a skinned "
					"primitive have no weight; they follow the skin's first joint");
			// A mirroring transform reverses the winding; restore it, so front faces stay front faces.
			if (determinant < 0.0)
				for (std::size_t corner = first; corner < corners.Vertices.size(); corner += 3)
				{
					std::swap(corners.Vertices[corner + 1], corners.Vertices[corner + 2]);
					if (skin.IsSkinned())
						std::swap(corners.Skin[corner + 1], corners.Skin[corner + 2]);
				}
			if (!normals)
				// Flat normals, as glTF prescribes for meshes without them.
				for (std::size_t corner = first; corner < corners.Vertices.size(); corner += 3)
				{
					const auto& p0 = corners.Vertices[corner].Position;
					const auto& p1 = corners.Vertices[corner + 1].Position;
					const auto& p2 = corners.Vertices[corner + 2].Position;
					const double u[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
					const double v[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
					double n[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
					const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
					for (int corner2 = 0; corner2 < 3; ++corner2)
						for (int row = 0; row < 3; ++row)
							corners.Vertices[corner + corner2].Normal[row] = length > 0.0 ? static_cast<float>(n[row] / length) : (row == 2 ? 1.0f : 0.0f);
				}
			return tangents != nullptr;
		}

		// Merges identical vertices, influences included, back into an indexed mesh.
		ModelMesh Weld(Corners& corners, std::vector<SkinJoint> palette)
		{
			ModelMesh mesh;
			std::vector<std::uint32_t> indices;
			indices.reserve(corners.Vertices.size());
			const bool skinned = !corners.Skin.empty();
			struct Key
			{
				std::array<std::byte, sizeof(ColorVertex) + sizeof(SkinVertex)> Bytes;
				bool operator==(const Key&) const = default;
			};
			struct Hash
			{
				std::size_t operator()(const Key& key) const noexcept
				{
					std::uint64_t hash = 14695981039346656037ull;
					for (const auto byte : key.Bytes)
						hash = (hash ^ std::to_integer<std::uint64_t>(byte)) * 1099511628211ull;
					return static_cast<std::size_t>(hash);
				}
			};
			std::unordered_map<Key, std::uint32_t, Hash> seen;
			seen.reserve(corners.Vertices.size());
			for (std::size_t corner = 0; corner < corners.Vertices.size(); ++corner)
			{
				Key key{};
				std::memcpy(key.Bytes.data(), &corners.Vertices[corner], sizeof(ColorVertex));
				if (skinned)
					std::memcpy(key.Bytes.data() + sizeof(ColorVertex), &corners.Skin[corner], sizeof(SkinVertex));
				const auto [found, added] = seen.emplace(key, static_cast<std::uint32_t>(mesh.Vertices.size()));
				if (added)
				{
					mesh.Vertices.push_back(corners.Vertices[corner]);
					if (skinned)
						mesh.Skin.push_back(corners.Skin[corner]);
				}
				indices.push_back(found->second);
			}
			SplitLods(mesh, indices, corners.Starts);
			if (skinned)
				mesh.Palette = std::move(palette);
			return mesh;
		}

		// The parts with the transforms that place their vertices, in full and then once for each LOD any of them has;
		// skinned when any of their nodes is.
		ModelMesh BuildMesh(const cgltf_data& data, const Scene& scene, const std::vector<std::pair<const Part*, Matrix>>& parts,
			const std::filesystem::path& path)
		{
			const bool skinned = std::any_of(parts.begin(), parts.end(), [](const auto& part) { return HasSkin(*part.first->Versions.Full.Node); });
			std::optional<Joints> joints;
			if (skinned)
				joints = FindJoints(data, scene, path);
			SkinPaletteBuilder palette;
			Corners corners;
			std::size_t triangles = 0;
			std::vector<PartVersions<DrawnPrimitive>> versions;
			for (const auto& [part, transform] : parts)
				versions.push_back(part->Versions);
			auto lods = LodNumbers(std::span<const PartVersions<DrawnPrimitive>>(versions));
			lods.insert(lods.begin(), 0);
			for (const auto lod : lods)
			{
				const auto start = corners.Vertices.size();
				corners.Starts.push_back(start);
				bool allTangents = true;
				for (const auto& [part, transform] : parts)
				{
					const auto& place = *part->Versions.Full.Node;
					const auto& drawn = part->Versions.At(lod);
					if (HasSkin(*drawn.Node) != HasSkin(place))
						GltfError(path, "mesh \"" + NodeName(data, *drawn.Node) + "\" and its full mesh must both have a skin, or neither");
					// A LOD takes its full mesh's place, wherever the file lays it out.
					const auto skin = skinned ? BindPrimitive(*drawn.Node, place, transform, scene, *joints, palette, path) :
						PrimitiveSkin{};
					allTangents = AppendPrimitive(drawn.Get(), transform, skin, corners, triangles, path) && allTangents;
				}
				// glTF prescribes MikkTSpace tangents when a mesh does not bring its own. Each version's apart: a LOD shares
				// edges with the full mesh.
				if (!allTangents)
					GenerateTangents(std::span(corners.Vertices).subspan(start));
			}
			return Weld(corners, palette.Take(corners.Skin));
		}

		// A node's translation, rotation and scale in glTF's axes, which animation channels override.
		struct NodeTrs
		{
			std::array<float, 3> Translation{};
			std::array<float, 4> Rotation{ 0.0f, 0.0f, 0.0f, 1.0f };
			std::array<float, 3> Scale{ 1.0f, 1.0f, 1.0f };
		};

		NodeTrs RestTrs(const cgltf_node& node)
		{
			NodeTrs result;
			if (node.has_translation)
				std::copy_n(node.translation, 3, result.Translation.begin());
			if (node.has_rotation)
				std::copy_n(node.rotation, 4, result.Rotation.begin());
			if (node.has_scale)
				std::copy_n(node.scale, 3, result.Scale.begin());
			return result;
		}

		// The same transform in the engine's axes: conjugating by ToEngine's rotation C maps a translation t to C t, a
		// rotation about axis a to the same angle about C a (C is a rotation, so a quaternion's axis maps as a vector), and
		// a scale to the same scales along the permuted axes.
		JointPose ToEnginePose(const NodeTrs& trs, const std::filesystem::path& path)
		{
			const auto& t = trs.Translation;
			const auto& r = trs.Rotation;
			const auto& s = trs.Scale;
			for (const float value : { t[0], t[1], t[2], r[0], r[1], r[2], r[3], s[0], s[1], s[2] })
				if (!std::isfinite(value))
					GltfError(path, "a joint's transform is not finite");
			const float length = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
			if (!(length > 0.0f))
				GltfError(path, "a joint has a zero rotation");
			const auto axis = ToEngine(r[0] / length, r[1] / length, r[2] / length);
			return { ToEngine(t[0], t[1], t[2]), { axis.X, axis.Y, axis.Z, r[3] / length },
				{ s[EngineAxis[0]], s[EngineAxis[1]], s[EngineAxis[2]] } };
		}

		// A joint's rest pose: its TRS, or its matrix decomposed (a node with a matrix cannot be animated).
		JointPose RestPose(const cgltf_node& node, const std::filesystem::path& path)
		{
			if (!node.has_matrix)
				return ToEnginePose(RestTrs(node), path);
			ModelFileNode decomposed;
			Decompose(EngineMatrix(node.matrix), decomposed);
			return { decomposed.Position, decomposed.Rotation, decomposed.Scale };
		}

		// The file's animations with their clip names (NameClips).
		std::vector<std::string> ClipNames(const cgltf_data& data)
		{
			std::vector<std::string> names;
			for (std::size_t index = 0; index < data.animations_count; ++index)
				names.emplace_back(data.animations[index].name ? data.animations[index].name : "");
			return NameClips(names);
		}

		// One animation channel read whole: its key times and values (with in and out tangents around each value for
		// CUBICSPLINE).
		struct Channel
		{
			cgltf_animation_path_type Target = cgltf_animation_path_type_invalid;
			cgltf_interpolation_type Interpolation = cgltf_interpolation_type_linear;
			std::size_t Components = 0;
			std::vector<float> Times;
			std::vector<float> Values;
		};

		Channel ReadChannel(const cgltf_animation_channel& source, const std::filesystem::path& path)
		{
			Channel channel;
			channel.Target = source.target_path;
			channel.Interpolation = source.sampler->interpolation;
			channel.Components = source.target_path == cgltf_animation_path_type_rotation ? 4 : 3;
			const auto* input = source.sampler->input;
			const auto* output = source.sampler->output;
			const std::size_t values = channel.Interpolation == cgltf_interpolation_type_cubic_spline ? 3 : 1;
			if (!input || !output || input->count == 0 || output->count != input->count * values ||
				cgltf_num_components(output->type) != channel.Components)
				GltfError(path, "an animation sampler's keys and values do not match");
			channel.Times.resize(input->count);
			channel.Values.resize(output->count * channel.Components);
			cgltf_accessor_unpack_floats(input, channel.Times.data(), channel.Times.size());
			cgltf_accessor_unpack_floats(output, channel.Values.data(), channel.Values.size());
			for (std::size_t index = 0; index < channel.Times.size(); ++index)
				if (!std::isfinite(channel.Times[index]) || (index > 0 && channel.Times[index] < channel.Times[index - 1]))
					GltfError(path, "an animation's key times are not finite and increasing");
			return channel;
		}

		// The channel's value at `time`, held before its first key and after its last.
		std::array<float, 4> Sample(const Channel& channel, double time)
		{
			const std::size_t count = channel.Times.size();
			const std::size_t components = channel.Components;
			const bool cubic = channel.Interpolation == cgltf_interpolation_type_cubic_spline;
			const auto at = [&](std::size_t key, std::size_t which) // which: 0 in-tangent, 1 value, 2 out-tangent
			{
				std::array<float, 4> result{};
				const std::size_t offset = cubic ? (key * 3 + which) * components : key * components;
				std::copy_n(channel.Values.begin() + static_cast<std::ptrdiff_t>(offset), components, result.begin());
				return result;
			};
			if (time <= channel.Times.front())
				return at(0, 1);
			if (time >= channel.Times.back())
				return at(count - 1, 1);
			const auto next = static_cast<std::size_t>(
				std::upper_bound(channel.Times.begin(), channel.Times.end(), static_cast<float>(time)) - channel.Times.begin());
			const std::size_t key = next - 1;
			const double span = channel.Times[next] - channel.Times[key];
			const double u = span > 0.0 ? (time - channel.Times[key]) / span : 0.0;
			const bool rotation = components == 4;
			std::array<float, 4> result{};
			if (channel.Interpolation == cgltf_interpolation_type_step)
				return at(key, 1);
			if (cubic)
			{
				// Hermite with tangents scaled by the key interval (glTF 2.0, Appendix C).
				const auto p0 = at(key, 1), m0 = at(key, 2), p1 = at(next, 1), m1 = at(next, 0);
				const double u2 = u * u, u3 = u2 * u;
				const double h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
				for (std::size_t index = 0; index < components; ++index)
					result[index] = static_cast<float>(h00 * p0[index] + h10 * span * m0[index] + h01 * p1[index] +
						h11 * span * m1[index]);
			}
			else if (rotation)
			{
				// Spherical interpolation along the shorter arc.
				const auto q0 = at(key, 1);
				auto q1 = at(next, 1);
				double dot = 0.0;
				for (std::size_t index = 0; index < 4; ++index)
					dot += static_cast<double>(q0[index]) * q1[index];
				if (dot < 0.0)
				{
					for (auto& value : q1)
						value = -value;
					dot = -dot;
				}
				double w0 = 1.0 - u, w1 = u;
				if (dot < 0.9995)
				{
					const double angle = std::acos(std::min(dot, 1.0));
					const double sine = std::sin(angle);
					w0 = std::sin((1.0 - u) * angle) / sine;
					w1 = std::sin(u * angle) / sine;
				}
				for (std::size_t index = 0; index < 4; ++index)
					result[index] = static_cast<float>(w0 * q0[index] + w1 * q1[index]);
			}
			else
			{
				const auto v0 = at(key, 1), v1 = at(next, 1);
				for (std::size_t index = 0; index < components; ++index)
					result[index] = static_cast<float>(v0[index] + (v1[index] - v0[index]) * u);
			}
			return result;
		}

		std::string Format(float value)
		{
			return std::format("{:.6g}", value);
		}

		std::string WrapMode(const cgltf_texture_view& view)
		{
			// glTF's default sampler repeats.
			const auto* sampler = view.texture ? view.texture->sampler : nullptr;
			const bool clamp = sampler && sampler->wrap_s == cgltf_wrap_mode_clamp_to_edge && sampler->wrap_t == cgltf_wrap_mode_clamp_to_edge;
			return clamp ? "clamp" : "repeat";
		}
	}

	ModelMesh DecodeGltfMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part)
	{
		const auto document = Load(bytes, path);
		const auto scene = Walk(*document, path);
		std::vector<std::pair<const Part*, Matrix>> selected;
		if (part.empty())
			// The file's own ID: every part merged in model space.
			for (const auto& entry : scene.Parts)
				selected.emplace_back(&entry, entry.World);
		else if (part.starts_with('#'))
		{
			// One material's parts, merged the same way.
			for (const auto& entry : scene.Parts)
				if (MergedPartPath(entry.Material) == part)
					selected.emplace_back(&entry, entry.World);
			if (selected.empty())
				GltfError(path, "no part of the file has the material of \"" + std::string(part) + "\"");
		}
		else
		{
			const auto found = std::find_if(scene.Parts.begin(), scene.Parts.end(), [&](const Part& entry) { return entry.Path == part; });
			if (found == scene.Parts.end())
				GltfError(path, "the file has no part \"" + std::string(part) + "\"; if it was renamed, repair its ID with "
					"RavenSceneTool rename-part");
			// A part draws in its node's own space; a primitive of a multi-primitive node sits at its node.
			selected.emplace_back(&*found, Identity());
		}
		return BuildMesh(*document, scene, selected, path);
	}

	std::vector<ModelFileNode> ReadGltfNodes(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		auto scene = Walk(*document, path);
		std::vector<ModelFileNode> result;
		std::vector<std::int32_t> places(scene.Nodes.size(), -1);
		for (std::size_t index = 0; index < scene.Nodes.size(); ++index)
		{
			if (scene.OnlyLods[index])
				continue;
			auto& node = scene.Nodes[index];
			if (node.Parent >= 0)
				node.Parent = places[static_cast<std::size_t>(node.Parent)];
			places[index] = static_cast<std::int32_t>(result.size());
			result.push_back(std::move(node));
		}
		return result;
	}

	std::vector<std::filesystem::path> ListGltfBuffers(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Parse(bytes, path);
		std::vector<std::filesystem::path> files;
		for (cgltf_size index = 0; index < document->buffers_count; ++index)
		{
			const char* uri = document->buffers[index].uri;
			if (!uri || std::strncmp(uri, "data:", 5) == 0 || std::strstr(uri, "://"))
				continue;
			std::string text = uri;
			cgltf_decode_uri(text.data());
			text.resize(std::strlen(text.c_str()));
			files.push_back(path.parent_path() / PathFromUtf8(text));
		}
		return files;
	}

	std::vector<std::string> ListGltfParts(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		const auto scene = Walk(*document, path);
		for (const auto& problem : scene.Problems)
			Log(LogLevel::Warning, PathToUtf8(path) + ": " + problem);
		std::vector<std::string> parts;
		for (const auto& part : scene.Parts)
			parts.push_back(part.Path);
		// The file's own ID already merges a model of one material.
		const auto materials = PartMaterials(scene.Nodes);
		if (materials.size() > 1)
			for (const auto material : materials)
				parts.push_back(MergedPartPath(material));
		return parts;
	}

	GltfMaterials ReadGltfMaterials(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		const auto& data = *document;
		GltfMaterials result;
		const auto stem = PathToUtf8(path.stem());
		for (std::size_t index = 0; index < data.images_count; ++index)
		{
			const auto& image = data.images[index];
			GltfImage entry;
			if (image.buffer_view)
			{
				const auto* start = cgltf_buffer_view_data(image.buffer_view);
				if (!start)
					GltfError(path, "an embedded image has no data");
				const auto* first = reinterpret_cast<const std::byte*>(start);
				entry.Embedded.assign(first, first + image.buffer_view->size);
				const std::string mime = image.mime_type ? image.mime_type : "";
				const bool jpeg = mime == "image/jpeg" || (entry.Embedded.size() > 2 && entry.Embedded[0] == std::byte{0xff});
				entry.File = PathFromUtf8(stem + ".images/" + std::to_string(index) + (jpeg ? ".jpg" : ".png"));
			}
			else if (image.uri && std::strncmp(image.uri, "data:", 5) == 0)
				GltfError(path, "data URIs in images are not supported; save the model as .glb or with image files");
			else if (image.uri)
			{
				std::string uri = image.uri;
				cgltf_decode_uri(uri.data());
				uri.resize(std::strlen(uri.c_str()));
				entry.File = PathFromUtf8(uri);
			}
			else
				GltfError(path, "an image has neither a file nor data");
			result.Images.push_back(std::move(entry));
		}
		const auto imageOf = [&](const cgltf_texture_view& view) -> std::int64_t
		{
			return view.texture && view.texture->image ? view.texture->image - data.images : -1;
		};
		for (std::size_t index = 0; index < data.materials_count; ++index)
		{
			const auto& material = data.materials[index];
			GltfMaterial entry;
			entry.Name = material.name && *material.name ? material.name : "Material" + std::to_string(index);
			const auto& pbr = material.pbr_metallic_roughness;
			std::string text = "raven-material 1\n# glTF material \"" + entry.Name + "\" of " + PathToUtf8(path.filename()) +
				", written by the importer (docs/VisualQualityDesign.md, V2).\n";
			const auto texture = [&](const char* slot, const cgltf_texture_view& view, bool srgb)
			{
				const auto image = imageOf(view);
				if (image < 0)
					return;
				if (srgb)
					result.Images[static_cast<std::size_t>(image)].Srgb = true;
				text += std::string("texture ") + slot + " {image " + std::to_string(image) + "} " + WrapMode(view) + "\n";
			};
			const float* base = material.has_pbr_metallic_roughness ? pbr.base_color_factor : nullptr;
			const float baseColor[4] = { base ? base[0] : 1.0f, base ? base[1] : 1.0f, base ? base[2] : 1.0f, base ? base[3] : 1.0f };
			text += "base-color";
			for (const float component : baseColor)
				text += " " + Format(std::clamp(component, 0.0f, 64.0f));
			text += "\n";
			if (material.has_pbr_metallic_roughness)
			{
				texture("base-color", pbr.base_color_texture, true);
				texture("orm", pbr.metallic_roughness_texture, false);
			}
			texture("normal", material.normal_texture, false);
			texture("emissive", material.emissive_texture, true);
			const bool packedOcclusion = imageOf(material.occlusion_texture) >= 0 &&
				imageOf(material.occlusion_texture) == imageOf(pbr.metallic_roughness_texture);
			text += "metallic " + Format(material.has_pbr_metallic_roughness ? std::clamp(pbr.metallic_factor, 0.0f, 1.0f) : 0.0f) + "\n";
			text += "roughness " + Format(material.has_pbr_metallic_roughness ? std::clamp(pbr.roughness_factor, 0.0f, 1.0f) : 1.0f) + "\n";
			if (imageOf(material.normal_texture) >= 0)
				text += "normal-scale " + Format(std::clamp(material.normal_texture.scale, 0.0f, 16.0f)) + "\n";
			// The engine reads occlusion from the orm texture's red channel: a separate occlusion texture is
			// not sampled, and an orm texture without packed occlusion must not darken the surface.
			text += "occlusion-strength " + Format(packedOcclusion ? std::clamp(material.occlusion_texture.scale, 0.0f, 1.0f) :
				0.0f) + "\n";
			const float* emissive = material.emissive_factor;
			if (emissive[0] > 0.0f || emissive[1] > 0.0f || emissive[2] > 0.0f)
			{
				// glTF's emissive is relative; the engine maps 1 to 1,000 cd/m², a bright lamp surface or screen.
				const float strength = material.has_emissive_strength ? material.emissive_strength.emissive_strength : 1.0f;
				text += "emissive " + Format(std::clamp(emissive[0], 0.0f, 64.0f)) + " " + Format(std::clamp(emissive[1], 0.0f, 64.0f)) +
					" " + Format(std::clamp(emissive[2], 0.0f, 64.0f)) + "\n";
				text += "emissive-luminance " + Format(std::clamp(1000.0f * strength, 0.0f, 1.0e9f)) + "\n";
			}
			// Blended materials draw cut out until the engine has sorted transparency for meshes.
			if (material.alpha_mode == cgltf_alpha_mode_mask || material.alpha_mode == cgltf_alpha_mode_blend)
				text += "alpha-cutoff " + Format(material.alpha_mode == cgltf_alpha_mode_mask ?
					std::clamp(material.alpha_cutoff, 0.0f, 1.0f) : 0.5f) + "\n";
			text += "lit\n";
			entry.Text = std::move(text);
			result.Materials.push_back(std::move(entry));
		}
		return result;
	}

	ModelSkeleton ReadGltfSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		const auto scene = Walk(*document, path, false);
		const auto joints = FindJoints(*document, scene, path);
		ModelSkeleton result;
		for (const auto index : joints.Nodes)
		{
			const auto& node = scene.Nodes[index];
			ModelJoint joint;
			joint.Name = node.Name;
			joint.Path = node.Path;
			// Every ancestor of a joint is a joint (FindJoints).
			joint.Parent = node.Parent >= 0
				? static_cast<std::int32_t>(joints.Index.at(scene.Sources[static_cast<std::size_t>(node.Parent)])) : -1;
			joint.Rest = RestPose(*scene.Sources[index], path);
			result.Joints.push_back(std::move(joint));
		}
		return result;
	}

	std::vector<std::string> ListGltfClips(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return ClipNames(*Load(bytes, path));
	}

	ModelClip DecodeGltfClip(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view name)
	{
		const auto document = Load(bytes, path);
		const auto names = ClipNames(*document);
		const auto found = std::find(names.begin(), names.end(), name);
		if (found == names.end())
			GltfError(path, "the file has no animation \"" + std::string(name) + "\"");
		const auto& animation = document->animations[found - names.begin()];
		const auto scene = Walk(*document, path, false);
		const auto joints = FindJoints(*document, scene, path);
		// Each joint's channels; channels on other nodes and morph-target weights are not part of a skeletal clip.
		std::vector<std::vector<Channel>> channels(joints.Nodes.size());
		double start = std::numeric_limits<double>::infinity(), end = -start;
		for (std::size_t index = 0; index < animation.channels_count; ++index)
		{
			const auto& source = animation.channels[index];
			if (!source.sampler || source.target_path == cgltf_animation_path_type_weights ||
				source.target_path == cgltf_animation_path_type_invalid)
				continue;
			auto channel = ReadChannel(source, path);
			start = std::min(start, static_cast<double>(channel.Times.front()));
			end = std::max(end, static_cast<double>(channel.Times.back()));
			if (const auto joint = joints.Index.find(source.target_node); joint != joints.Index.end())
				channels[joint->second].push_back(std::move(channel));
		}
		if (!std::isfinite(start))
			start = end = 0.0;
		const double duration = end - start;
		if (duration > MaxAnimationSeconds)
			GltfError(path, "animation " + *found + " is longer than " + std::to_string(static_cast<int>(MaxAnimationSeconds)) +
				" seconds");
		ModelClip clip;
		clip.Name = *found;
		for (const auto index : joints.Nodes)
			clip.Joints.push_back(scene.Nodes[index].Path);
		clip.Duration = static_cast<float>(duration);
		clip.FrameCount = ClipFrameCount(duration);
		clip.Poses.reserve(static_cast<std::size_t>(clip.FrameCount) * joints.Nodes.size());
		for (std::uint32_t frame = 0; frame < clip.FrameCount; ++frame)
		{
			const double time = start + ClipFrameTime(frame, clip.FrameCount, duration);
			for (std::size_t joint = 0; joint < joints.Nodes.size(); ++joint)
			{
				const auto& node = *scene.Sources[joints.Nodes[joint]];
				if (node.has_matrix)
				{
					clip.Poses.push_back(RestPose(node, path));
					continue;
				}
				auto trs = RestTrs(node);
				for (const auto& channel : channels[joint])
				{
					const auto value = Sample(channel, time);
					if (channel.Target == cgltf_animation_path_type_translation)
						std::copy_n(value.begin(), 3, trs.Translation.begin());
					else if (channel.Target == cgltf_animation_path_type_rotation)
						trs.Rotation = value;
					else
						std::copy_n(value.begin(), 3, trs.Scale.begin());
				}
				clip.Poses.push_back(ToEnginePose(trs, path));
			}
		}
		return clip;
	}
}
