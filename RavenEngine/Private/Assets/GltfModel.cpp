#include "Assets/GltfModel.hpp"

#include "Assets/MeshTangents.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Core/Files.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <memory>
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
		// Each external .bin buffer of a .gltf; the model file itself has MaxModelFileBytes.
		constexpr std::size_t MaxBufferBytes = 1024ull * 1024 * 1024;

		[[noreturn]] void GltfError(const std::filesystem::path& path, const std::string& reason)
		{
			throw std::runtime_error("Cannot load glTF model " + PathToUtf8(path) + ": " + reason);
		}

		cgltf_result ReadFile(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size,
			void** data)
		{
			try
			{
				const auto bytes = Files::ReadBinary(PathFromUtf8(path), MaxBufferBytes);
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

		// Parses, loads the buffers (external files beside the model, embedded or data URIs) and validates.
		Document Load(std::span<const std::byte> bytes, const std::filesystem::path& path)
		{
			cgltf_options options{};
			options.file.read = ReadFile;
			options.file.release = ReleaseFile;
			cgltf_data* raw = nullptr;
			if (cgltf_parse(&options, bytes.data(), bytes.size(), &raw) != cgltf_result_success)
				GltfError(path, "not a valid glTF 2.0 file");
			Document document(raw);
			const auto utf8 = PathToUtf8(path);
			if (cgltf_load_buffers(&options, document.get(), utf8.c_str()) != cgltf_result_success)
				GltfError(path, "a buffer it references cannot be read");
			if (cgltf_validate(document.get()) != cgltf_result_success)
				GltfError(path, "its data is inconsistent (cgltf_validate)");
			return document;
		}

		// glTF's axes (+Y up, +Z forward, +X left) to the engine's (+Z up, +Y forward, +X right): a rotation.
		Vec3 ToEngine(float x, float y, float z)
		{
			return { -x, z, y };
		}

		using Matrix = std::array<double, 16>;

		// glTF's column-major 4x4 matrix, re-expressed in the engine's axes: C * M * C^T.
		Matrix EngineMatrix(const cgltf_float* m)
		{
			// Rows of C: engine x = -gx, engine y = gz, engine z = gy.
			constexpr int axis[3] = { 0, 2, 1 };
			constexpr double sign[3] = { -1.0, 1.0, 1.0 };
			Matrix result{};
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
				{
					const int sourceRow = row < 3 ? axis[row] : 3;
					const int sourceColumn = column < 3 ? axis[column] : 3;
					const double rowSign = row < 3 ? sign[row] : 1.0;
					const double columnSign = column < 3 ? sign[column] : 1.0;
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

		// One part of the file: a node and, for a mesh of several primitives, one of them.
		struct Part
		{
			std::string Path;
			const cgltf_node* Node = nullptr;
			std::size_t Primitive = 0;
			// The node's transform up to the model root, in the engine's axes.
			Matrix World = Identity();
		};

		struct Scene
		{
			std::vector<ModelFileNode> Nodes;
			std::vector<Part> Parts;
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

		// The default scene's nodes, parents first, with unique name paths, and its parts.
		Scene Walk(const cgltf_data& data, const std::filesystem::path& path)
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
						scene.Parts.push_back({ entry.Path, &node, 0, world });
						scene.Nodes.push_back(std::move(entry));
					}
					else
					{
						const auto nodePath = entry.Path;
						scene.Nodes.push_back(std::move(entry));
						for (std::size_t primitive = 0; primitive < node.mesh->primitives_count; ++primitive)
						{
							ModelFileNode child;
							child.Name = "Primitive" + std::to_string(primitive);
							child.Path = unique(nodePath + "/" + child.Name);
							child.Parent = self;
							child.Mesh = true;
							const auto* material = node.mesh->primitives[primitive].material;
							child.Material = material ? static_cast<std::int32_t>(material - data.materials) : -1;
							scene.Parts.push_back({ child.Path, &node, primitive, world });
							scene.Nodes.push_back(std::move(child));
						}
					}
				}
				else
					scene.Nodes.push_back(std::move(entry));
				for (std::size_t child = node.children_count; child-- > 0;)
					stack.push_back({ node.children[child], self, world });
			}
			if (scene.Parts.empty())
				GltfError(path, "it has no mesh");
			return scene;
		}

		const cgltf_accessor* Attribute(const cgltf_primitive& primitive, cgltf_attribute_type type)
		{
			for (std::size_t index = 0; index < primitive.attributes_count; ++index)
				if (primitive.attributes[index].type == type && primitive.attributes[index].index == 0)
					return primitive.attributes[index].data;
			return nullptr;
		}

		float Finite(float value, const std::filesystem::path& path)
		{
			if (!std::isfinite(value))
				GltfError(path, "a vertex value is not finite");
			return value;
		}

		// Appends one primitive as unwelded triangles in the space `transform` maps to, and reports whether
		// it brought tangents for every vertex.
		bool AppendPrimitive(const cgltf_primitive& primitive, const Matrix& transform, std::vector<ColorVertex>& corners,
			std::size_t& triangles, const std::filesystem::path& path)
		{
			if (primitive.type != cgltf_primitive_type_triangles)
				GltfError(path, "only triangle meshes are supported");
			const auto* positions = Attribute(primitive, cgltf_attribute_type_position);
			if (!positions || positions->count == 0)
				GltfError(path, "a primitive has no positions");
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
			const double normalMatrix[9] = { (e * i - f * h) / determinant, -(b * i - c * h) / determinant, (b * f - c * e) / determinant,
				-(d * i - f * g) / determinant, (a * i - c * g) / determinant, -(a * f - c * d) / determinant,
				(d * h - e * g) / determinant, -(a * h - b * g) / determinant, (a * e - b * d) / determinant };

			const std::size_t first = corners.size();
			corners.reserve(first + count);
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
						world[row] = normalMatrix[row * 3] * n.X + normalMatrix[row * 3 + 1] * n.Y + normalMatrix[row * 3 + 2] * n.Z;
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
				corners.push_back(out);
			}
			// A mirroring transform reverses the winding; restore it, so front faces stay front faces.
			if (determinant < 0.0)
				for (std::size_t corner = first; corner < corners.size(); corner += 3)
					std::swap(corners[corner + 1], corners[corner + 2]);
			if (!normals)
				// Flat normals, as glTF prescribes for meshes without them.
				for (std::size_t corner = first; corner < corners.size(); corner += 3)
				{
					const auto& p0 = corners[corner].Position;
					const auto& p1 = corners[corner + 1].Position;
					const auto& p2 = corners[corner + 2].Position;
					const double u[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
					const double v[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
					double n[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
					const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
					for (int corner2 = 0; corner2 < 3; ++corner2)
						for (int row = 0; row < 3; ++row)
							corners[corner + corner2].Normal[row] = length > 0.0 ? static_cast<float>(n[row] / length) : (row == 2 ? 1.0f : 0.0f);
				}
			return tangents != nullptr;
		}

		// Merges identical vertices back into an indexed mesh.
		ModelMesh Weld(std::vector<ColorVertex>& corners)
		{
			ModelMesh mesh;
			mesh.Indices.reserve(corners.size());
			struct Key
			{
				std::array<std::byte, sizeof(ColorVertex)> Bytes;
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
			seen.reserve(corners.size());
			for (const auto& corner : corners)
			{
				Key key;
				std::memcpy(key.Bytes.data(), &corner, sizeof(ColorVertex));
				const auto [found, added] = seen.emplace(key, static_cast<std::uint32_t>(mesh.Vertices.size()));
				if (added)
					mesh.Vertices.push_back(corner);
				mesh.Indices.push_back(found->second);
			}
			return mesh;
		}

		ModelMesh BuildMesh(const std::vector<std::pair<const Part*, Matrix>>& parts, const std::filesystem::path& path)
		{
			std::vector<ColorVertex> corners;
			std::size_t triangles = 0;
			bool allTangents = true;
			for (const auto& [part, transform] : parts)
				allTangents = AppendPrimitive(part->Node->mesh->primitives[part->Primitive], transform, corners, triangles, path) &&
					allTangents;
			// glTF prescribes MikkTSpace tangents when a mesh does not bring its own.
			if (!allTangents)
				GenerateTangents(corners);
			return Weld(corners);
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
		else
		{
			const auto found = std::find_if(scene.Parts.begin(), scene.Parts.end(), [&](const Part& entry) { return entry.Path == part; });
			if (found == scene.Parts.end())
				GltfError(path, "the file has no part \"" + std::string(part) + "\"; if it was renamed, repair its ID with "
					"RavenSceneTool rename-part");
			// A part draws in its node's own space; a primitive of a multi-primitive node sits at its node.
			selected.emplace_back(&*found, Identity());
		}
		return BuildMesh(selected, path);
	}

	std::vector<ModelFileNode> ReadGltfNodes(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		return Walk(*document, path).Nodes;
	}

	std::vector<std::string> ListGltfParts(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		const auto document = Load(bytes, path);
		std::vector<std::string> parts;
		for (const auto& part : Walk(*document, path).Parts)
			parts.push_back(part.Path);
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
}
