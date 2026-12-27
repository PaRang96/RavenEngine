// Guards mesh LODs (docs/CrowdsDesign.md, CR2), the engine's and the artist's, with the setting that places them, and the
// parts merged by material: culling, skinning and every crowd step after them rely on these.

#include "Assets/ContentIndex.hpp"
#include "Assets/MeshLods.hpp"
#include "Assets/ModelFile.hpp"
#include "Assets/ModelLods.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Support/Check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		// Tests run in the repository's root (Tests/CMakeLists.txt).
		const std::filesystem::path Meshes = "Games/Samples/Content/Meshes";

		ModelMesh Decode(const std::filesystem::path& path)
		{
			return DecodeModelMesh(ReadModelBytes(path), path, "");
		}

		// Every triangle's corners with their skin, whatever the order of vertices and triangles.
		std::vector<std::array<unsigned char, 3 * (sizeof(ColorVertex) + sizeof(SkinVertex))>> Triangles(const ModelMesh& mesh)
		{
			std::vector<std::array<unsigned char, 3 * (sizeof(ColorVertex) + sizeof(SkinVertex))>> result(mesh.Indices.size() / 3);
			for (std::size_t triangle = 0; triangle < result.size(); ++triangle)
			{
				std::array<std::array<unsigned char, sizeof(ColorVertex) + sizeof(SkinVertex)>, 3> corners{};
				for (std::size_t corner = 0; corner < 3; ++corner)
				{
					const auto index = mesh.Indices[triangle * 3 + corner];
					std::memcpy(corners[corner].data(), &mesh.Vertices[index], sizeof(ColorVertex));
					if (!mesh.Skin.empty())
						std::memcpy(corners[corner].data() + sizeof(ColorVertex), &mesh.Skin[index], sizeof(SkinVertex));
				}
				// The same triangle may start at another corner; its winding must not change.
				std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
				std::memcpy(result[triangle].data(), corners.data(), sizeof(corners));
			}
			std::sort(result.begin(), result.end());
			return result;
		}

		void CheckLods(const ModelMesh& mesh)
		{
			RAVEN_CHECK(mesh.Lods.size() + 1 <= RAVEN_MESH_LODS);
			std::size_t triangles = mesh.Indices.size();
			std::size_t vertices = mesh.Vertices.size();
			std::size_t first = 0;
			float error = 0.0f;
			for (const auto& lod : mesh.Lods)
			{
				RAVEN_CHECK(lod.FirstIndex == first && lod.IndexCount % 3 == 0 && lod.IndexCount != 0);
				RAVEN_CHECK(lod.IndexCount < triangles && lod.VertexCount <= vertices);
				RAVEN_CHECK(std::isfinite(lod.Error) && lod.Error >= error);
				std::uint32_t highest = 0;
				for (std::uint32_t index = 0; index < lod.IndexCount; ++index)
					highest = std::max(highest, mesh.LodIndices[lod.FirstIndex + index]);
				// Exactly the mesh's first vertices, so a LOD can be skinned alone.
				RAVEN_CHECK(highest + 1 == lod.VertexCount);
				triangles = lod.IndexCount;
				vertices = lod.VertexCount;
				first += lod.IndexCount;
				error = lod.Error;
			}
			RAVEN_CHECK(first == mesh.LodIndices.size());
		}
	}

	void Knight()
	{
		const auto before = Decode(Meshes / "KayKit/Knight.fbx");
		auto mesh = before;
		BuildMeshLods(mesh);
		CheckLods(mesh);
		RAVEN_CHECK(mesh.Lods.size() == 4 && mesh.Skin.size() == mesh.Vertices.size());
		// The full mesh draws the same triangles.
		RAVEN_CHECK(Triangles(mesh) == Triangles(before));
		if (mesh.Lods.empty())
			return;
		// Down to about a hundred triangles, without straying by a tenth of its height.
		RAVEN_CHECK(mesh.Lods.back().IndexCount / 3 <= 120 && mesh.Lods.back().Error < 0.254f);
		RAVEN_CHECK(mesh.Vertices.size() == before.Vertices.size());
		// Every import of the same file agrees, which keeps players' and developers' pictures alike.
		auto again = before;
		BuildMeshLods(again);
		RAVEN_CHECK(again.LodIndices == mesh.LodIndices && again.Indices == mesh.Indices);
	}

	// A character's LODs leave out what its outside hides (a head in a helmet); any other mesh keeps it, since a
	// building is seen from within too.
	void HiddenTriangles()
	{
		auto mesh = Decode(Meshes / "Sphere.fbx");
		const auto outer = static_cast<std::uint32_t>(mesh.Vertices.size());
		const auto outerIndices = mesh.Indices.size();
		constexpr float InnerScale = 0.8f;
		for (std::uint32_t index = 0; index < outer; ++index)
		{
			auto vertex = mesh.Vertices[index];
			for (auto& axis : vertex.Position)
				axis *= InnerScale;
			mesh.Vertices.push_back(vertex);
		}
		for (std::size_t index = 0; index < outerIndices; ++index)
			mesh.Indices.push_back(mesh.Indices[index] + outer);
		// Half way between the two spheres, which have a radius of half a metre and InnerScale of it.
		const float between = 0.5f * (1.0f + InnerScale) / 2.0f;
		const auto innerCorners = [between](const ModelMesh& built)
		{
			return std::count_if(built.LodIndices.begin(), built.LodIndices.end(), [&](std::uint32_t index)
			{
				const auto& p = built.Vertices[index].Position;
				return std::hypot(p[0], p[1], p[2]) < between;
			});
		};
		auto building = mesh;
		BuildMeshLods(building);
		CheckLods(building);
		RAVEN_CHECK(!building.Lods.empty() && innerCorners(building) > 0);
		mesh.Skin.assign(mesh.Vertices.size(), SkinVertex{ { 0, 0, 0, 0 }, { 255, 0, 0, 0 } });
		BuildMeshLods(mesh);
		CheckLods(mesh);
		RAVEN_CHECK(!mesh.Lods.empty() && innerCorners(mesh) == 0);
		// The full mesh keeps everything.
		RAVEN_CHECK(mesh.Indices.size() == 2 * outerIndices);
	}

	// A glTF whose parts have several materials decodes to one merged mesh for each.
	void MergedByMaterial()
	{
		const auto path = Meshes / "Walker.gltf";
		const auto bytes = ReadModelBytes(path);
		std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		const std::string body = R"({"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"indices":3})";
		const auto at = text.find(body);
		RAVEN_CHECK(at != std::string::npos);
		if (at == std::string::npos)
			return;
		// The walker's body four times: once without a material, twice with the first, once with the second.
		const auto with = [&](const char* material) { return "," + body.substr(0, body.size() - 1) + ",\"material\":" + material + "}"; };
		text.insert(at + body.size(), with("0") + with("1") + with("0"));
		text.insert(1, R"("materials":[{"name":"Cloth"},{"name":"Steel"}],)");
		const auto count = [&](const std::string& part)
		{
			return DecodeModelMesh(std::as_bytes(std::span(text)), path, part).Indices.size();
		};
		const auto one = Decode(path).Indices.size();
		RAVEN_CHECK(count("") == 4 * one);
		RAVEN_CHECK(count(MergedPartPath(-1)) == one && count(MergedPartPath(0)) == 2 * one && count(MergedPartPath(1)) == one);
		RAVEN_CHECK_THROWS(count(MergedPartPath(2)));
	}

	// Names decide which nodes are LODs: single ones, whole groups of them, and repeated names in their order.
	void LodNames()
	{
		const std::vector<LodNode> nodes{ { "House_LOD0", -1, false }, { "Wall", 0, true }, { "Roof", 0, true },
			{ "House_lod1", -1, false }, { "Wall", 3, true }, { "Chair", -1, true }, { "Chair", -1, true },
			{ "Chair_LOD2", -1, true }, { "Chair_LOD2", -1, true }, { "Tree_LOD1", -1, true }, { "Chair_LOD7", -1, true },
			{ "Plan_LOD", -1, true }, { "Crate_LOD123", -1, true } };
		std::vector<std::string> problems;
		const auto links = LinkLods(nodes, problems);
		const std::vector<std::int32_t> expected{ -1, -1, -1, -1, 1, -1, -1, 5, 6, -1, -1, -1, -1 };
		for (std::size_t node = 0; node < nodes.size(); ++node)
			RAVEN_CHECK(links[node].Full == expected[node]);
		RAVEN_CHECK(links[4].Lod == 1 && links[8].Lod == 2);
		// The tree has no full mesh, and LOD7 is past the last.
		RAVEN_CHECK(problems.size() == 2);
	}

	// Two meshes as an FBX file, the second a simpler version of the first laid out beside it.
	std::string QuadFile(const std::string& lodName)
	{
		return "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
			"Objects:  {\n"
			"\tGeometry: 1, \"Geometry::\", \"Mesh\" {\n\t\tVertices: *15 {\n\t\t\ta: 0,0,0,100,0,0,100,100,0,0,100,0,50,50,0\n\t\t}\n"
			"\t\tPolygonVertexIndex: *12 {\n\t\t\ta: 0,1,-5,1,2,-5,2,3,-5,3,0,-5\n\t\t}\n\t\tGeometryVersion: 124\n\t}\n"
			"\tGeometry: 2, \"Geometry::\", \"Mesh\" {\n\t\tVertices: *12 {\n\t\t\ta: 0,0,0,100,0,0,100,100,0,0,100,0\n\t\t}\n"
			"\t\tPolygonVertexIndex: *6 {\n\t\t\ta: 0,1,-3,0,2,-4\n\t\t}\n\t\tGeometryVersion: 124\n\t}\n"
			"\tModel: 10, \"Model::Quad\", \"Mesh\" {\n\t\tVersion: 232\n\t}\n"
			"\tModel: 20, \"Model::" + lodName + "\", \"Mesh\" {\n\t\tVersion: 232\n\t\tProperties70:  {\n"
			"\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",300,0,0\n\t\t}\n\t}\n}\n"
			"Connections:  {\n\tC: \"OO\",1,10\n\tC: \"OO\",10,0\n\tC: \"OO\",2,20\n\tC: \"OO\",20,0\n}\n";
	}

	// The walker with a second body, named as a LOD or not.
	std::string WalkerFile(const std::string& lodName)
	{
		const auto bytes = ReadModelBytes(Meshes / "Walker.gltf");
		std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		const std::string scene = R"("nodes":[0,11])";
		const std::string body = R"({"name":"Body","mesh":0,"skin":0})";
		RAVEN_CHECK(text.contains(scene) && text.contains(body));
		if (!text.contains(scene) || !text.contains(body))
			return text;
		text.replace(text.find(scene), scene.size(), R"("nodes":[0,11,12])");
		text.insert(text.find(body) + body.size(), R"(,{"name":")" + lodName + R"(","mesh":0,"skin":0,"translation":[3,0,0]})");
		return text;
	}

	// A LOD in the file belongs to its full mesh, takes its place and is no part; under another name it is one.
	void ArtistLods(const std::filesystem::path& path, const std::string& full, std::string (*write)(const std::string&),
		std::size_t fullTriangles, std::size_t lodTriangles)
	{
		const auto file = write(full + "_LOD1");
		const auto bytes = std::as_bytes(std::span(file));
		RAVEN_CHECK(ListModelParts(bytes, path) == std::vector<std::string>{ full });
		const auto nodes = ReadModelNodes(bytes, path);
		RAVEN_CHECK(std::count_if(nodes.begin(), nodes.end(), [](const ModelFileNode& node) { return node.Mesh; }) == 1);
		for (const std::string& part : { std::string(), full })
		{
			auto mesh = DecodeModelMesh(bytes, path, part);
			RAVEN_CHECK(mesh.Indices.size() == fullTriangles * 3 && mesh.Lods.size() == 1 && mesh.LodIndices.size() == lodTriangles * 3);
			BuildMeshLods(mesh);
			RAVEN_CHECK(mesh.Lods.size() == 1 && mesh.Lods[0].VertexCount != 0 && mesh.Lods[0].Error < 1.0e-5f);
		}
		const auto apart = write(full + "Copy");
		const auto both = std::as_bytes(std::span(apart));
		RAVEN_CHECK(ListModelParts(both, path).size() == 2 && DecodeModelMesh(both, path).Lods.empty());
	}

	// The sidecar's `lods` line, and what it does to a mesh.
	void Setting()
	{
		const auto read = [](const std::string& text)
		{
			std::istringstream input(text);
			return ReadLodSettings(input);
		};
		RAVEN_CHECK(read("off").Off && read("0.5 0.125").Sizes == (std::array{ 0.5f, 0.125f, 0.0f, 0.0f }));
		for (const char* text : { "off", "0.5 0.125", "0.3" })
			RAVEN_CHECK(FormatLodSettings(read(text)) == text);
		for (const char* text : { "", "off 0.5", "0.2 0.3", "0", "1.5", "half", "0.5 0.4 0.3 0.2 0.1" })
			RAVEN_CHECK_THROWS(read(text));
		const std::string line = "raven-asset 1\nid 11111111-1111-4111-8111-111111111111\nkind mesh\nlods 0.5 0.125\n";
		RAVEN_CHECK(FormatSidecar(ParseSidecar(std::as_bytes(std::span(line)), "a")) == line);

		const auto knight = Decode(Meshes / "KayKit/Knight.fbx");
		auto without = knight;
		BuildMeshLods(without, read("off"));
		RAVEN_CHECK(without.Lods.empty() && without.LodIndices.empty() && Triangles(without) == Triangles(knight));
		auto usual = knight, placed = knight;
		BuildMeshLods(usual);
		BuildMeshLods(placed, read("0.5 0.25"));
		RAVEN_CHECK(placed.Lods.size() == 4 && usual.Lods.size() == 4);
		if (placed.Lods.size() != 4 || usual.Lods.size() != 4)
			return;
		// Half the size is twice the error; the LODs the setting leaves out keep the engine's.
		RAVEN_CHECK(std::abs(placed.Lods[1].Error - 2.0f * placed.Lods[0].Error) < 1.0e-6f);
		RAVEN_CHECK(placed.Lods[2].Error == usual.Lods[2].Error && placed.Lods[3].Error == usual.Lods[3].Error);
	}

	// Meshes with nothing to gain keep only themselves, and an empty one is left alone.
	void SimpleMeshes()
	{
		auto cube = Decode(Meshes / "Cube.fbx");
		BuildMeshLods(cube);
		RAVEN_CHECK(cube.Lods.empty() && cube.LodIndices.empty());
		ModelMesh nothing;
		BuildMeshLods(nothing);
		RAVEN_CHECK(nothing.Lods.empty() && nothing.Vertices.empty());
	}
}

int main()
{
	return RavenTests::Run("MeshLodTests", []
	{
		RavenTests::Knight();
		RavenTests::HiddenTriangles();
		RavenTests::MergedByMaterial();
		RavenTests::LodNames();
		RavenTests::ArtistLods("Quad.fbx", "Quad", RavenTests::QuadFile, 4, 2);
		RavenTests::ArtistLods(RavenTests::Meshes / "Walker.gltf", "Body", RavenTests::WalkerFile, 132, 132);
		RavenTests::Setting();
		RavenTests::SimpleMeshes();
	});
}
