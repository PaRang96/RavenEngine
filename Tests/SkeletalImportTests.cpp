// Guards skeletal import (docs/SkeletalAnimationDesign.md, A1): skeletons, skins and clips read from FBX and
// glTF agree with the walker test character's known answers (Games/Samples/Tools/WalkerModel.cpp, written by
// `SamplesTool create-walker-model`): its joints' rest positions, its mesh's bind pose and its animated joints.

#include "Assets/ContentIndex.hpp"
#include "Assets/ModelFile.hpp"
#include "Raven/Assets/AssetCatalog.hpp"
#include "Raven/Math/Transform.hpp"
#include "Support/Check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <span>
#include <string>
#include <vector>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		constexpr double Pi = std::numbers::pi;
		// Positions agree within a tenth of a millimetre.
		constexpr float Tolerance = 1.0e-4f;

		// The walker in its authoring space: Y up, facing +Z, centimetres.
		struct Point
		{
			double X = 0, Y = 0, Z = 0;
		};

		// Both formats arrive in the engine's axes, which are Blender's (+Z up, metres): the authored +Y up becomes +Z,
		// and the model's front (+Z) faces -Y, so an FBX and a glTF of one character stand and face alike.
		struct Format
		{
			const char* File;
			Vec3 ToEngine(Point authored) const
			{
				return { float(authored.X / 100), float(-authored.Z / 100), float(authored.Y / 100) };
			}
		};

		const Format Formats[] = { { "Games/Samples/Content/Meshes/Walker.fbx" }, { "Games/Samples/Content/Meshes/Walker.gltf" } };

		// The skeleton lists joints depth first, parents before children, in the file's child order.
		const char* const JointPaths[] = { "Hips", "Hips/Spine", "Hips/Spine/Head", "Hips/Spine/UpperArm.L",
			"Hips/Spine/UpperArm.L/Forearm.L", "Hips/Spine/UpperArm.R", "Hips/Spine/UpperArm.R/Forearm.R", "Hips/Thigh.L",
			"Hips/Thigh.L/Shin.L", "Hips/Thigh.R", "Hips/Thigh.R/Shin.R" };
		const int JointParents[] = { -1, 0, 1, 1, 3, 1, 5, 0, 7, 0, 9 };
		constexpr std::size_t Hips = 0, Head = 2, Forearm = 4, Shin = 8;

		bool Near(Vec3 a, Vec3 b)
		{
			return std::abs(a.X - b.X) <= Tolerance && std::abs(a.Y - b.Y) <= Tolerance && std::abs(a.Z - b.Z) <= Tolerance;
		}

		Vec3 Origin(const Mat4& matrix)
		{
			return { matrix(0, 3), matrix(1, 3), matrix(2, 3) };
		}

		Vec3 Apply(const Mat4& matrix, Vec3 point)
		{
			const auto result = matrix * Vec4{ point.X, point.Y, point.Z, 1.0f };
			return { result.X, result.Y, result.Z };
		}

		// Joint-to-model matrices of one pose of the skeleton.
		std::vector<Mat4> ModelMatrices(const ModelSkeleton& skeleton, const JointPose* poses)
		{
			std::vector<Mat4> result;
			for (std::size_t joint = 0; joint < skeleton.Joints.size(); ++joint)
			{
				const auto local = JointPoseMatrix(poses[joint]);
				const auto parent = skeleton.Joints[joint].Parent;
				result.push_back(parent < 0 ? local : result[static_cast<std::size_t>(parent)] * local);
			}
			return result;
		}

		Point RotateX(Point p, double degrees)
		{
			const double a = degrees * Pi / 180;
			return { p.X, p.Y * std::cos(a) - p.Z * std::sin(a), p.Y * std::sin(a) + p.Z * std::cos(a) };
		}

		Point RotateZ(Point p, double degrees)
		{
			const double a = degrees * Pi / 180;
			return { p.X * std::cos(a) - p.Y * std::sin(a), p.X * std::sin(a) + p.Y * std::cos(a), p.Z };
		}

		Point Add(Point a, Point b)
		{
			return { a.X + b.X, a.Y + b.Y, a.Z + b.Z };
		}

		void CheckSharedRules()
		{
			const std::array<SkinInfluence, 5> five{ { { 1, 0.1f }, { 2, 0.4f }, { 3, 0.2f }, { 4, 0.05f }, { 5, 0.25f } } };
			const auto packed = PackSkinWeights(five);
			RAVEN_CHECK(packed.has_value());
			if (packed)
			{
				// The four largest, largest first, renormalized to 255ths.
				RAVEN_CHECK(packed->Joints[0] == 2 && packed->Joints[1] == 5 && packed->Joints[2] == 3 && packed->Joints[3] == 1);
				RAVEN_CHECK(packed->Weights[0] + packed->Weights[1] + packed->Weights[2] + packed->Weights[3] == 255);
				// 0.4 / 0.95 of 255 is 107.4; the leftover units go to the largest remainders (0.84, then 0.68).
				RAVEN_CHECK(packed->Weights[0] == 107 && packed->Weights[2] == 54 && packed->Weights[3] == 27);
			}
			const std::array<SkinInfluence, 2> none{ { { 1, 0.0f }, { 2, -1.0f } } };
			RAVEN_CHECK(!PackSkinWeights(none).has_value());
			const std::array<SkinInfluence, 3> thirds{ { { 0, 1.0f }, { 1, 1.0f }, { 2, 1.0f } } };
			const auto even = PackSkinWeights(thirds);
			RAVEN_CHECK(even && even->Weights[0] + even->Weights[1] + even->Weights[2] == 255);

			RAVEN_CHECK(ClipFrameCount(1.0) == 31 && ClipFrameCount(2.0) == 61 && ClipFrameCount(0.0) == 1);
			RAVEN_CHECK(ClipFrameCount(1.01) == 32 && ClipFrameTime(31, 32, 1.01) == 1.01);
			const std::vector<std::string> names{ "Walk", "", "Walk", "a#b" };
			const auto named = NameClips(names);
			RAVEN_CHECK(named.size() == 4 && named[0] == "Walk" && named[1] == "(unnamed)" && named[2] == "Walk#2" &&
				named[3] == "a\\#b");
		}

		void CheckSkeleton(const Format& format, const ModelSkeleton& skeleton)
		{
			RAVEN_CHECK(skeleton.Joints.size() == std::size(JointPaths));
			if (skeleton.Joints.size() != std::size(JointPaths))
				return;
			for (std::size_t joint = 0; joint < skeleton.Joints.size(); ++joint)
				RAVEN_CHECK(skeleton.Joints[joint].Path == JointPaths[joint] && skeleton.Joints[joint].Parent == JointParents[joint]);
			std::vector<JointPose> rest;
			for (const auto& joint : skeleton.Joints)
				rest.push_back(joint.Rest);
			const auto models = ModelMatrices(skeleton, rest.data());
			RAVEN_CHECK(Near(Origin(models[Hips]), format.ToEngine({ 0, 100, 0 })));
			RAVEN_CHECK(Near(Origin(models[Shin]), format.ToEngine({ 10, 45, 0 })));
			RAVEN_CHECK(Near(Origin(models[Head]), format.ToEngine({ 0, 150, 0 })));
			// The forearm hangs from the shoulder, its upper arm turned 70 degrees down.
			RAVEN_CHECK(Near(Origin(models[Forearm]), format.ToEngine(Add({ 19, 142, 0 }, RotateZ({ 26, 0, 0 }, -70)))));
		}

		// The mesh is stored in the bind pose, so skinning it with the rest pose gives it back, in model space: a
		// whole-file decode stores model space, a part its node's space, which `storedToModel` maps from.
		void CheckBindPose(const ModelSkeleton& skeleton, const ModelMesh& mesh, const Mat4& storedToModel = Mat4::Identity())
		{
			RAVEN_CHECK(!mesh.Palette.empty() && mesh.Skin.size() == mesh.Vertices.size());
			std::vector<JointPose> rest;
			for (const auto& joint : skeleton.Joints)
				rest.push_back(joint.Rest);
			const auto models = ModelMatrices(skeleton, rest.data());
			std::size_t wrong = 0, blended = 0;
			for (std::size_t vertex = 0; vertex < mesh.Skin.size(); ++vertex)
			{
				const auto& skin = mesh.Skin[vertex];
				const Vec3 position{ mesh.Vertices[vertex].Position[0], mesh.Vertices[vertex].Position[1],
					mesh.Vertices[vertex].Position[2] };
				Vec3 skinned{};
				int total = 0;
				for (std::size_t slot = 0; slot < 4; ++slot)
				{
					total += skin.Weights[slot];
					if (skin.Weights[slot] == 0)
						continue;
					const auto& entry = mesh.Palette[skin.Joints[slot]];
					skinned = skinned + Apply(models[entry.Joint] * entry.InverseBind, position) * (skin.Weights[slot] / 255.0f);
				}
				blended += skin.Weights[1] != 0 ? 1 : 0;
				wrong += total != 255 || !Near(skinned, Apply(storedToModel, position)) ? 1 : 0;
			}
			RAVEN_CHECK(wrong == 0);
			// The shins' top corners blend with the thighs.
			RAVEN_CHECK(blended != 0);
		}

		void CheckWalk(const Format& format, const ModelSkeleton& skeleton, const ModelClip& walk)
		{
			RAVEN_CHECK(walk.Name == "Walk" && walk.FrameCount == 31 && std::abs(walk.Duration - 1.0f) < 1.0e-6f);
			RAVEN_CHECK(walk.Joints.size() == skeleton.Joints.size() && walk.Poses.size() == 31 * skeleton.Joints.size());
			if (walk.Poses.size() != 31 * skeleton.Joints.size())
				return;
			for (std::size_t joint = 0; joint < walk.Joints.size(); ++joint)
				RAVEN_CHECK(walk.Joints[joint] == skeleton.Joints[joint].Path);
			// Frame 6, 0.2 seconds in: the hips bob, the left thigh swings forward and the knee bends, and the left
			// arm swings back from its rest pose.
			constexpr int Frame = 6;
			const double t = Frame / 30.0;
			const auto models = ModelMatrices(skeleton, walk.Poses.data() + Frame * skeleton.Joints.size());
			const Point hips{ 0, 100 + 2 * std::cos(4 * Pi * t), 0 };
			const Point knee = Add(Add(hips, { 10, -12, 0 }), RotateX({ 0, -43, 0 }, 30 * std::sin(2 * Pi * t)));
			RAVEN_CHECK(Near(Origin(models[Hips]), format.ToEngine(hips)));
			RAVEN_CHECK(Near(Origin(models[Shin]), format.ToEngine(knee)));
			const Point elbow = Add(Add(hips, { 19, 42, 0 }), RotateZ(RotateX({ 26, 0, 0 }, -20 * std::sin(2 * Pi * t)), -70));
			RAVEN_CHECK(Near(Origin(models[Forearm]), format.ToEngine(elbow)));
			// The last frame is the end of the cycle, as the first.
			const auto last = ModelMatrices(skeleton, walk.Poses.data() + 30 * skeleton.Joints.size());
			const auto first = ModelMatrices(skeleton, walk.Poses.data());
			RAVEN_CHECK(Near(Origin(last[Shin]), Origin(first[Shin])));
		}

		std::span<const std::byte> Bytes(const std::string& text)
		{
			return std::as_bytes(std::span(text.data(), text.size()));
		}

		// The sidecar's skeleton and clip lines (T1): IDs derive from the model's, recorded lines survive the file
		// losing them, and only a model with joints records clips.
		void CheckSidecar()
		{
			const auto model = AssetId::Parse("f2ad3f04-44b2-4bda-918e-4a93661f7bd8");
			const Sidecar fresh{ model, AssetKind::Mesh, std::nullopt, {} };
			const auto first = UpdateClipTable(fresh, true, { "Walk", "Idle" });
			RAVEN_CHECK(first.Changed && first.AddedSkeleton && first.Added.size() == 2 && first.Missing.empty());
			RAVEN_CHECK(first.Updated.Skeleton == DeriveAssetId(model, "skeleton") &&
				first.Updated.Clips[1].Id == DeriveAssetId(model, "clip/Idle"));
			const auto text = FormatSidecar(first.Updated);
			const auto read = ParseSidecar(Bytes(text), "Walker.fbx.ravenasset");
			RAVEN_CHECK(read.Skeleton == first.Updated.Skeleton && read.Clips.size() == 2 && read.Clips[0].Path == "Walk" &&
				read.Clips[0].Id == first.Updated.Clips[0].Id);
			RAVEN_CHECK(!UpdateClipTable(read, true, { "Walk", "Idle" }).Changed);
			// "Idle" renamed in the file: its line stays and is reported; the new name gets a new ID.
			const auto renamed = UpdateClipTable(read, true, { "Walk", "Rest" });
			RAVEN_CHECK(renamed.Changed && renamed.Added.size() == 1 && renamed.Missing.size() == 1 &&
				renamed.Missing[0].Path == "Idle" && renamed.Updated.Clips.size() == 3);
			const auto lost = UpdateClipTable(read, false, {});
			RAVEN_CHECK(lost.MissingSkeleton && lost.Updated.Skeleton == read.Skeleton && lost.Missing.size() == 2);
			const auto still = UpdateClipTable(fresh, false, { "Take 001" });
			RAVEN_CHECK(!still.Changed && !still.Updated.Skeleton && still.Updated.Clips.empty());

			RAVEN_CHECK_THROWS(ParseSidecar(Bytes("raven-asset 1\nid " + model.ToString() + "\nkind skeleton\n"), "a"));
			RAVEN_CHECK_THROWS(ParseSidecar(Bytes("raven-asset 1\nid " + model.ToString() + "\nkind mesh\nclip \"Walk\" " +
				first.Updated.Clips[0].Id.ToString() + "\n"), "a"));
			RAVEN_CHECK_THROWS(ParseSidecar(Bytes("raven-asset 1\nid " + model.ToString() + "\nkind texture\nskeleton " +
				model.ToString() + "\n"), "a"));

			// A clip's record names its clip; a texture cannot name a part of its file.
			AssetCatalog catalog;
			catalog.Register({ first.Updated.Clips[0].Id, AssetKind::Animation, "Meshes/Walker.fbx", "Walk" });
			RAVEN_CHECK(catalog.Get(first.Updated.Clips[0].Id).Part == "Walk");
			RAVEN_CHECK_THROWS(catalog.Register({ AssetId::Generate(), AssetKind::Texture, "a.png", "Walk" }));
		}

		void CheckFormat(const Format& format)
		{
			const std::filesystem::path path = format.File;
			const auto bytes = ReadModelBytes(path);
			const auto skeleton = ReadModelSkeleton(bytes, path);
			CheckSkeleton(format, skeleton);
			CheckBindPose(skeleton, DecodeModelMesh(bytes, path));
			// A part decodes in its node's space. The body node sits at the root, where ufbx's part space turns FBX's
			// Y up into Z up.
			const auto nodes = ReadModelNodes(bytes, path);
			const auto body = std::find_if(nodes.begin(), nodes.end(), [](const ModelFileNode& node) { return node.Path == "Body"; });
			RAVEN_CHECK(body != nodes.end() && body->Parent < 0);
			if (body != nodes.end())
				CheckBindPose(skeleton, DecodeModelMesh(bytes, path, "Body"),
					JointPoseMatrix({ body->Position, body->Rotation, body->Scale }));
			const auto clips = ListModelClips(bytes, path);
			RAVEN_CHECK(clips.size() == 2 && clips[0] == "Walk" && clips[1] == "Idle");
			CheckWalk(format, skeleton, DecodeModelClip(bytes, path, "Walk"));
			const auto idle = DecodeModelClip(bytes, path, "Idle");
			RAVEN_CHECK(idle.FrameCount == 61 && std::abs(idle.Duration - 2.0f) < 1.0e-6f);
			RAVEN_CHECK_THROWS(DecodeModelClip(bytes, path, "Run"));
		}
	}
}

int main()
{
	return RavenTests::Run("SkeletalImportTests", []
	{
		RavenTests::CheckSharedRules();
		RavenTests::CheckSidecar();
		for (const auto& format : RavenTests::Formats)
			RavenTests::CheckFormat(format);
	});
}
