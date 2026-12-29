#include "CastModel.hpp"

#include "GltfWriter.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace Samples
{
	namespace
	{
		constexpr double Pi = std::numbers::pi;
		// Keys per second.
		constexpr int KeyRate = 30;
		constexpr std::size_t WantedJoints = 150, WantedVertices = 30000;
		// Each joint's piece: rings along the bone, corners around it.
		constexpr int Rings = 8, Corners = 25;

		struct Vector
		{
			double X = 0, Y = 0, Z = 0;
		};
		Vector operator+(Vector a, Vector b) { return { a.X + b.X, a.Y + b.Y, a.Z + b.Z }; }
		Vector operator*(Vector a, double b) { return { a.X * b, a.Y * b, a.Z * b }; }
		Vector Cross(Vector a, Vector b) { return { a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X }; }
		double Length(Vector a) { return std::hypot(a.X, a.Y, a.Z); }
		Vector Unit(Vector a) { return a * (1 / Length(a)); }

		enum class Part { Hips, Spine, Chest, Neck, Head, Shoulder, UpperArm, Forearm, Hand, Finger, Thigh, Shin, Foot, Toe, Cloth };

		// No joint is turned in the rest pose; a bone points along Along.
		struct Joint
		{
			std::string Name;
			int Parent = -1;
			Part Kind = Part::Hips;
			// Metres, from the parent.
			Vector At;
			Vector Along;
			double Radius = 0;
			// 1 on its left side, -1 on its right.
			int Side = 0;
			// Which finger or strand, and how far along it.
			int Strand = 0, Link = 0;
		};

		std::vector<Joint> MakeJoints()
		{
			std::vector<Joint> joints;
			const auto add = [&](Joint joint)
			{
				joints.push_back(std::move(joint));
				return static_cast<int>(joints.size()) - 1;
			};
			// Links in a row, each at the end of the one before.
			const auto hang = [&](const std::string& name, int parent, Part kind, Vector at, Vector along, double radius, int side,
				int strand, int links)
			{
				for (int link = 0; link < links; ++link)
				{
					parent = add({ std::format("{}.{}.{}", name, strand, link), parent, kind, at, along, radius, side, strand, link });
					at = along;
				}
			};
			const int hips = add({ "Hips", -1, Part::Hips, { 0, .95, 0 }, { 0, .12, 0 }, .15 });
			const int spine = add({ "Spine", hips, Part::Spine, { 0, .1, 0 }, { 0, .2, 0 }, .14 });
			const int chest = add({ "Chest", spine, Part::Chest, { 0, .2, 0 }, { 0, .22, 0 }, .18 });
			const int neck = add({ "Neck", chest, Part::Neck, { 0, .25, 0 }, { 0, .08, 0 }, .06 });
			const int head = add({ "Head", neck, Part::Head, { 0, .08, 0 }, { 0, .22, 0 }, .11 });
			for (const int side : { 1, -1 })
			{
				const std::string end = side > 0 ? ".L" : ".R";
				const Vector shoulder{ .12 * side, 0, 0 }, upper{ .04 * side, -.28, 0 }, fore{ .02 * side, -.25, 0 };
				const Vector thigh{ 0, -.43, 0 }, shin{ 0, -.42, 0 }, foot{ 0, -.02, .14 };
				int parent = add({ "Shoulder" + end, chest, Part::Shoulder, { .06 * side, .2, 0 }, shoulder, .07, side });
				parent = add({ "UpperArm" + end, parent, Part::UpperArm, shoulder, upper, .055, side });
				parent = add({ "Forearm" + end, parent, Part::Forearm, upper, fore, .045, side });
				const int hand = add({ "Hand" + end, parent, Part::Hand, fore, { 0, -.09, 0 }, .04, side });
				for (int finger = 0; finger < 5; ++finger)
					hang("Finger" + end, hand, Part::Finger, { 0, -.08, (finger - 2) * .018 }, { 0, -.03, 0 }, .009, side, finger, 3);
				parent = add({ "Thigh" + end, hips, Part::Thigh, { .1 * side, -.02, 0 }, thigh, .085, side });
				parent = add({ "Shin" + end, parent, Part::Shin, thigh, shin, .06, side });
				parent = add({ "Foot" + end, parent, Part::Foot, shin, foot, .045, side });
				add({ "Toe" + end, parent, Part::Toe, foot, { 0, 0, .07 }, .035, side });
			}
			for (int strand = 0; strand < 5; ++strand)
				hang("Cloak", chest, Part::Cloth, { (strand - 2) * .08, .18, -.17 }, { 0, -.14, -.01 }, .05, 0, strand, 7);
			for (int strand = 0; strand < 8; ++strand)
			{
				const double angle = 2 * Pi * strand / 8;
				hang("Skirt", hips, Part::Cloth, { .17 * std::cos(angle), .02, .15 * std::sin(angle) }, { 0, -.1, 0 }, .05, 0, strand, 4);
			}
			for (int strand = 0; strand < 4; ++strand)
				hang("Hair", head, Part::Cloth, { (strand - 1.5) * .045, .18, -.08 }, { 0, -.05, -.005 }, .03, 0, strand, 8);
			if (joints.size() != WantedJoints || joints.size() * Rings * Corners != WantedVertices)
				throw std::logic_error("The cast's character must have 150 joints and 30,000 vertices");
			return joints;
		}

		// How a clip moves: degrees of stride, of bending knees and elbows, and of cloth trailing behind.
		struct Clip
		{
			const char* Name;
			double Seconds;
			double Stride = 0, Knee = 0, Elbow = 8, Trail = 0;
			double Slash = 0, Crouch = 0, Flinch = 0;
		};
		constexpr Clip Clips[] = {
			{ .Name = "Idle", .Seconds = 2 },
			{ .Name = "Walk", .Seconds = 1, .Stride = 26, .Knee = 45, .Elbow = 18, .Trail = 2.5 },
			{ .Name = "Run", .Seconds = .7, .Stride = 45, .Knee = 85, .Elbow = 75, .Trail = 6 },
			{ .Name = "Slash", .Seconds = .9, .Slash = 1 },
			{ .Name = "Dodge", .Seconds = .6, .Trail = 3, .Crouch = 1 },
			{ .Name = "Flinch", .Seconds = .4, .Flinch = 1 } };

		// From 0 at `from` to 1 at `to`, easing in and out.
		double Ease(double value, double from, double to)
		{
			const double t = std::clamp((value - from) / (to - from), 0.0, 1.0);
			return t * t * (3 - 2 * t);
		}

		// Degrees about X, Y and Z, `round` from 0 at the clip's start to 1 at its end. A bone that hangs swings forward
		// with a negative X. Every joint moves a little in every clip, so no curve can be left out of the file.
		Vector Turn(const Clip& clip, const Joint& joint, double round)
		{
			const double circle = 2 * Pi * round;
			const double step = circle + (joint.Side < 0 ? Pi : 0);
			const double small = std::sin(circle + joint.Strand * .9 + joint.Link * .6);
			const double bump = std::sin(Pi * round);
			// Up behind the head, down across the body, and back.
			const double raised = clip.Slash * (joint.Side < 0 ? Ease(round, 0, .3) - Ease(round, .34, .48) : 0);
			const double cut = clip.Slash * (joint.Side < 0 ? Ease(round, .34, .48) - Ease(round, .6, 1) : 0);
			switch (joint.Kind)
			{
			case Part::Hips: return { small, 0, clip.Stride * .06 * std::sin(circle) };
			case Part::Spine: return { small + 25 * clip.Crouch * bump, clip.Stride * .15 * std::sin(circle), 0 };
			case Part::Chest: return { small - 18 * clip.Flinch * bump, clip.Stride * -.25 * std::sin(circle) + 25 * clip.Slash * std::sin(circle), 0 };
			case Part::Neck: return { small, 0, small };
			case Part::Head: return { small - 14 * clip.Flinch * bump, 6 * std::sin(circle), 0 };
			case Part::Shoulder: return { 0, small, 2 * small };
			case Part::UpperArm: return { clip.Stride * .8 * std::sin(step) - 170 * raised - 70 * cut, 0, small + 6 * joint.Side };
			case Part::Forearm: return { -clip.Elbow - 4 * small - 50 * raised - 10 * cut, 0, 0 };
			case Part::Hand: return { 3 * small, 0, 0 };
			case Part::Finger: return { -3 * small, 0, -joint.Side * (22 + 4 * small) };
			case Part::Thigh: return { -clip.Stride * std::sin(step) - 60 * clip.Crouch * bump - small, 0, 0 };
			case Part::Shin: return { clip.Knee * (1 + std::cos(step)) / 2 + 105 * clip.Crouch * bump + 1 + small, 0, 0 };
			case Part::Foot: return { clip.Stride * .3 * std::sin(step) - 40 * clip.Crouch * bump, 0, 0 };
			case Part::Toe: return { -clip.Stride * .3 * (1 + std::sin(step)) / 2 - small, 0, 0 };
			case Part::Cloth: return { clip.Trail * (1 + .5 * small) + small, 0, small };
			}
			return {};
		}

		// Rz * Ry * Rx, as glTF stores it: X, Y, Z, W.
		std::array<float, 4> Quaternion(Vector degrees)
		{
			const auto half = [](double angle) { return angle * Pi / 360; };
			const double cx = std::cos(half(degrees.X)), sx = std::sin(half(degrees.X));
			const double cy = std::cos(half(degrees.Y)), sy = std::sin(half(degrees.Y));
			const double cz = std::cos(half(degrees.Z)), sz = std::sin(half(degrees.Z));
			return { static_cast<float>(sx * cy * cz - cx * sy * sz), static_cast<float>(cx * sy * cz + sx * cy * sz),
				static_cast<float>(cx * cy * sz - sx * sy * cz), static_cast<float>(cx * cy * cz + sx * sy * sz) };
		}

		std::string WriteAnimation(GltfBuffer& buffer, const Clip& clip, const std::vector<Joint>& joints)
		{
			const int keys = static_cast<int>(std::lround(clip.Seconds * KeyRate)) + 1;
			const auto round = [&](int key) { return static_cast<double>(key) / (keys - 1); };
			std::vector<float> times;
			for (int key = 0; key < keys; ++key)
				times.push_back(static_cast<float>(key) / KeyRate);
			const auto input = buffer.Add(times, GltfFloat, "SCALAR", times.size(),
				std::format(",\"min\":[0],\"max\":[{:.9g}]", times.back()));
			std::string samplers, channels;
			int count = 0;
			const auto write = [&](const std::vector<float>& values, std::size_t joint, const char* type, const char* path)
			{
				const auto output = buffer.Add(values, GltfFloat, type, static_cast<std::size_t>(keys));
				const char* comma = count ? "," : "";
				samplers += std::format("{}{{\"input\":{},\"output\":{},\"interpolation\":\"LINEAR\"}}", comma, input, output);
				channels += std::format("{}{{\"sampler\":{},\"target\":{{\"node\":{},\"path\":\"{}\"}}}}", comma, count++, joint, path);
			};
			for (std::size_t joint = 0; joint < joints.size(); ++joint)
			{
				std::vector<float> turns;
				for (int key = 0; key < keys; ++key)
				{
					const auto turn = Quaternion(Turn(clip, joints[joint], round(key)));
					turns.insert(turns.end(), turn.begin(), turn.end());
				}
				write(turns, joint, "VEC4", "rotation");
			}
			// The hips also go up and down: twice a stride, and once in a crouch.
			std::vector<float> places;
			for (int key = 0; key < keys; ++key)
			{
				const auto& at = joints[0].At;
				places.insert(places.end(), { static_cast<float>(at.X), static_cast<float>(at.Y - .0009 * clip.Stride *
					(1 - std::cos(4 * Pi * round(key))) - .004 * std::sin(2 * Pi * round(key)) -
					.28 * clip.Crouch * std::sin(Pi * round(key))), static_cast<float>(at.Z) });
			}
			write(places, 0, "VEC3", "translation");
			return std::format("{{\"name\":\"{}\",\"samplers\":[{}],\"channels\":[{}]}}", clip.Name, samplers, channels);
		}

		// One rounded piece for each bone, a little longer than it, so neighbours overlap. Its ends share their weight with
		// the bones before and after.
		int WriteMesh(GltfBuffer& buffer, const std::vector<Joint>& joints, const std::vector<Vector>& places, std::string& attributes)
		{
			std::vector<float> positions, normals, weights;
			std::vector<std::uint8_t> influences;
			std::vector<std::uint16_t> indices;
			std::array<float, 3> low{ 1e9f, 1e9f, 1e9f }, high{ -1e9f, -1e9f, -1e9f };
			for (std::size_t index = 0; index < joints.size(); ++index)
			{
				const auto& joint = joints[index];
				int child = -1;
				for (std::size_t other = index + 1; other < joints.size() && child < 0; ++other)
					if (joints[other].Parent == static_cast<int>(index))
						child = static_cast<int>(other);
				const auto axis = Unit(joint.Along);
				const auto across = Unit(Cross(axis, std::abs(axis.X) < .9 ? Vector{ 1, 0, 0 } : Vector{ 0, 1, 0 }));
				const auto third = Cross(axis, across);
				const double half = Length(joint.Along) / 2 + joint.Radius * .4;
				const auto middle = places[index] + joint.Along * .5;
				const auto first = static_cast<int>(positions.size() / 3);
				for (int ring = 0; ring < Rings; ++ring)
				{
					// Not quite to the poles, where the corners would fall together.
					const double angle = Pi * (ring + .15) / (Rings - 1 + .3), along = -std::cos(angle), out = std::sin(angle);
					for (int corner = 0; corner < Corners; ++corner)
					{
						const double turn = 2 * Pi * corner / Corners;
						const auto radial = across * std::cos(turn) + third * std::sin(turn);
						const auto position = middle + axis * (along * half) + radial * (out * joint.Radius);
						const auto normal = Unit(axis * (along / half) + radial * (out / joint.Radius));
						const std::array values{ static_cast<float>(position.X), static_cast<float>(position.Y), static_cast<float>(position.Z) };
						for (std::size_t side = 0; side < 3; ++side)
						{
							low[side] = std::min(low[side], values[side]);
							high[side] = std::max(high[side], values[side]);
						}
						positions.insert(positions.end(), values.begin(), values.end());
						normals.insert(normals.end(), { static_cast<float>(normal.X), static_cast<float>(normal.Y), static_cast<float>(normal.Z) });
						const double place = (along + 1) / 2;
						const auto before = joint.Parent < 0 ? 0.0 : std::max(0.0, .5 - 2 * place);
						const auto after = child < 0 ? 0.0 : std::max(0.0, 2 * place - 1.5);
						influences.insert(influences.end(), { static_cast<std::uint8_t>(index), static_cast<std::uint8_t>(std::max(joint.Parent, 0)),
							static_cast<std::uint8_t>(std::max(child, 0)), 0 });
						weights.insert(weights.end(), { static_cast<float>(1 - before - after), static_cast<float>(before), static_cast<float>(after), 0.0f });
						if (ring + 1 == Rings)
							continue;
						const int next = (corner + 1) % Corners;
						const int a = first + ring * Corners + corner, b = first + ring * Corners + next;
						for (const int vertex : { a, b, b + Corners, a, b + Corners, a + Corners })
							indices.push_back(static_cast<std::uint16_t>(vertex));
					}
				}
			}
			const auto count = positions.size() / 3;
			attributes = std::format("{{\"POSITION\":{},", buffer.Add(positions, GltfFloat, "VEC3", count,
				std::format(",\"min\":[{:.9g},{:.9g},{:.9g}],\"max\":[{:.9g},{:.9g},{:.9g}]", low[0], low[1], low[2], high[0], high[1], high[2])));
			attributes += std::format("\"NORMAL\":{},", buffer.Add(normals, GltfFloat, "VEC3", count));
			attributes += std::format("\"JOINTS_0\":{},", buffer.Add(influences, GltfUnsignedByte, "VEC4", count));
			attributes += std::format("\"WEIGHTS_0\":{}}}", buffer.Add(weights, GltfFloat, "VEC4", count));
			return buffer.Add(indices, GltfUnsignedShort, "SCALAR", indices.size());
		}
	}

	std::string CreateCastGltf()
	{
		const auto joints = MakeJoints();
		// Nothing is turned in the rest pose, so a joint's place is the sum of the steps to it.
		std::vector<Vector> places;
		std::vector<float> inverseBinds;
		for (const auto& joint : joints)
		{
			places.push_back(joint.Parent < 0 ? joint.At : places[static_cast<std::size_t>(joint.Parent)] + joint.At);
			const auto back = places.back() * -1;
			inverseBinds.insert(inverseBinds.end(), { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0,
				static_cast<float>(back.X), static_cast<float>(back.Y), static_cast<float>(back.Z), 1 });
		}
		GltfBuffer buffer;
		std::string attributes;
		const auto indices = WriteMesh(buffer, joints, places, attributes);
		const auto binds = buffer.Add(inverseBinds, GltfFloat, "MAT4", joints.size());
		std::string animations, nodes, list;
		for (const auto& clip : Clips)
			animations += (animations.empty() ? "" : ",") + WriteAnimation(buffer, clip, joints);
		for (std::size_t index = 0; index < joints.size(); ++index)
		{
			std::string children;
			for (std::size_t child = index + 1; child < joints.size(); ++child)
				if (joints[child].Parent == static_cast<int>(index))
					children += (children.empty() ? "" : ",") + std::to_string(child);
			const auto& at = joints[index].At;
			nodes += std::format("{{\"name\":\"{}\",\"translation\":[{:.9g},{:.9g},{:.9g}]{}}},", joints[index].Name, at.X, at.Y, at.Z,
				children.empty() ? "" : ",\"children\":[" + children + "]");
			list += (index ? "," : "") + std::to_string(index);
		}
		nodes += "{\"name\":\"Body\",\"mesh\":0,\"skin\":0}";
		return std::format("{{\"asset\":{{\"version\":\"2.0\",\"generator\":\"SamplesTool create-cast-model "
			"(docs/CharactersDesign.md, CH6)\"}},\"scene\":0,\"scenes\":[{{\"nodes\":[0,{}]}}],\"nodes\":[{}],"
			"\"meshes\":[{{\"name\":\"Body\",\"primitives\":[{{\"attributes\":{},\"indices\":{}}}]}}],"
			"\"skins\":[{{\"joints\":[{}],\"inverseBindMatrices\":{},\"skeleton\":0}}],\"animations\":[{}],"
			"\"buffers\":[{{\"byteLength\":{},\"uri\":\"data:application/octet-stream;base64,{}\"}}],"
			"\"bufferViews\":[{}],\"accessors\":[{}]}}\n", joints.size(), nodes, attributes, indices, list, binds, animations,
			buffer.Bytes.size(), Base64(buffer.Bytes), buffer.Views.str(), buffer.Accessors.str());
	}
}
