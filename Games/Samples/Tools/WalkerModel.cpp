#include "WalkerModel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <locale>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

namespace Samples
{
	namespace
	{
		constexpr double Pi = std::numbers::pi;
		// Keys per second; the importers sample at the same rate (docs/SkeletalAnimationDesign.md, T2).
		constexpr int KeyRate = 30;
		// FBX time units per second.
		constexpr std::int64_t FbxTicksPerSecond = 46186158000;
		// The FBX file is in centimetres, the glTF file in metres.
		constexpr double MetresPerCentimetre = 0.01;

		struct Point
		{
			double X = 0, Y = 0, Z = 0;
		};

		struct JointSpec
		{
			const char* Name;
			int Parent;
			// Centimetres, relative to the parent.
			Point Translation;
			// XYZ Euler angles in degrees: the rotation is Rz * Ry * Rx, as FBX's default order and Raven's.
			Point Rotation;
			// The joint's box in its own space, centimetres.
			Point BoxMin, BoxMax;
		};

		// Standing on the origin, facing +Z, Y up; the arms hang 20 degrees out from the body.
		constexpr JointSpec Joints[] = {
			{ "Hips", -1, { 0, 100, 0 }, {}, { -14, -12, -8 }, { 14, 6, 8 } },
			{ "Spine", 0, { 0, 6, 0 }, {}, { -15, 0, -9 }, { 15, 40, 9 } },
			{ "Head", 1, { 0, 44, 0 }, {}, { -9, 0, -10 }, { 9, 22, 10 } },
			{ "Thigh.L", 0, { 10, -12, 0 }, {}, { -6, -43, -6 }, { 6, 0, 6 } },
			{ "Shin.L", 3, { 0, -43, 0 }, {}, { -5, -45, -5 }, { 5, 0, 5 } },
			{ "Thigh.R", 0, { -10, -12, 0 }, {}, { -6, -43, -6 }, { 6, 0, 6 } },
			{ "Shin.R", 5, { 0, -43, 0 }, {}, { -5, -45, -5 }, { 5, 0, 5 } },
			{ "UpperArm.L", 1, { 19, 36, 0 }, { 0, 0, -70 }, { 0, -4, -4 }, { 26, 4, 4 } },
			{ "Forearm.L", 7, { 26, 0, 0 }, {}, { 0, -3.5, -3.5 }, { 24, 3.5, 3.5 } },
			{ "UpperArm.R", 1, { -19, 36, 0 }, { 0, 0, 70 }, { -26, -4, -4 }, { 0, 4, 4 } },
			{ "Forearm.R", 9, { -26, 0, 0 }, {}, { -24, -3.5, -3.5 }, { 0, 3.5, 3.5 } } };
		constexpr int JointCount = static_cast<int>(std::size(Joints));
		// The shins' top faces are weighed half by the thighs: the knees bend smoothly.
		constexpr int BlendedJoints[][2] = { { 4, 3 }, { 6, 5 } };

		// One animated component: a joint's rotation about an axis (degrees) or translation along one (centimetres),
		// as a function of the clip's time. Components no channel names keep their rest values.
		struct ChannelSpec
		{
			int Joint;
			bool Rotation;
			int Axis;
			double (*Value)(double time);
		};

		struct ClipSpec
		{
			const char* Name;
			double Duration;
			std::vector<ChannelSpec> Channels;
		};

		std::vector<ClipSpec> Clips()
		{
			return {
				{ "Walk", 1.0, {
					{ 0, false, 1, [](double t) { return 100 + 2 * std::cos(4 * Pi * t); } },
					{ 3, true, 0, [](double t) { return 30 * std::sin(2 * Pi * t); } },
					{ 4, true, 0, [](double t) { return 35 * (1 - std::cos(2 * Pi * t)) / 2; } },
					{ 5, true, 0, [](double t) { return -30 * std::sin(2 * Pi * t); } },
					{ 6, true, 0, [](double t) { return 35 * (1 + std::cos(2 * Pi * t)) / 2; } },
					{ 7, true, 0, [](double t) { return -20 * std::sin(2 * Pi * t); } },
					{ 9, true, 0, [](double t) { return 20 * std::sin(2 * Pi * t); } } } },
				{ "Idle", 2.0, {
					{ 1, true, 0, [](double t) { return 4 * std::sin(Pi * t); } },
					{ 2, true, 1, [](double t) { return 15 * std::sin(Pi * t); } } } } };
		}

		double Component(const Point& point, int axis)
		{
			return axis == 0 ? point.X : axis == 1 ? point.Y : point.Z;
		}

		void SetComponent(Point& point, int axis, double value)
		{
			(axis == 0 ? point.X : axis == 1 ? point.Y : point.Z) = value;
		}

		// A joint's rotation and translation at a key: the rest values with the clip's channels applied.
		struct KeyPose
		{
			Point Translation, Rotation;
		};

		KeyPose PoseAt(const ClipSpec& clip, int joint, double time)
		{
			KeyPose pose{ Joints[joint].Translation, Joints[joint].Rotation };
			for (const auto& channel : clip.Channels)
				if (channel.Joint == joint)
					SetComponent(channel.Rotation ? pose.Rotation : pose.Translation, channel.Axis, channel.Value(time));
			return pose;
		}

		// Column-major 4x4, as FBX's matrix arrays and glTF's are.
		using Matrix = std::array<double, 16>;

		Matrix Multiply(const Matrix& a, const Matrix& b)
		{
			Matrix result{};
			for (int column = 0; column < 4; ++column)
				for (int row = 0; row < 4; ++row)
					for (int k = 0; k < 4; ++k)
						result[column * 4 + row] += a[k * 4 + row] * b[column * 4 + k];
			return result;
		}

		Matrix Local(const Point& translation, const Point& degrees)
		{
			const double x = degrees.X * Pi / 180, y = degrees.Y * Pi / 180, z = degrees.Z * Pi / 180;
			const Matrix rx{ 1, 0, 0, 0, 0, std::cos(x), std::sin(x), 0, 0, -std::sin(x), std::cos(x), 0, 0, 0, 0, 1 };
			const Matrix ry{ std::cos(y), 0, -std::sin(y), 0, 0, 1, 0, 0, std::sin(y), 0, std::cos(y), 0, 0, 0, 0, 1 };
			const Matrix rz{ std::cos(z), std::sin(z), 0, 0, -std::sin(z), std::cos(z), 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
			auto result = Multiply(rz, Multiply(ry, rx));
			result[12] = translation.X;
			result[13] = translation.Y;
			result[14] = translation.Z;
			return result;
		}

		// The rest pose's joint-to-model matrices, centimetres.
		std::vector<Matrix> RestWorlds()
		{
			std::vector<Matrix> worlds;
			for (const auto& joint : Joints)
			{
				const auto local = Local(joint.Translation, joint.Rotation);
				worlds.push_back(joint.Parent < 0 ? local : Multiply(worlds[static_cast<std::size_t>(joint.Parent)], local));
			}
			return worlds;
		}

		// The inverse of a rotation and translation.
		Matrix InverseRigid(const Matrix& m)
		{
			Matrix result{};
			for (int row = 0; row < 3; ++row)
				for (int column = 0; column < 3; ++column)
					result[column * 4 + row] = m[row * 4 + column];
			for (int row = 0; row < 3; ++row)
				result[12 + row] = -(result[row] * m[12] + result[4 + row] * m[13] + result[8 + row] * m[14]);
			result[15] = 1;
			return result;
		}

		Point Transform(const Matrix& m, const Point& p)
		{
			return { m[0] * p.X + m[4] * p.Y + m[8] * p.Z + m[12], m[1] * p.X + m[5] * p.Y + m[9] * p.Z + m[13],
				m[2] * p.X + m[6] * p.Y + m[10] * p.Z + m[14] };
		}

		// The body in the rest pose: per box face, its four corners counter-clockwise seen from outside, each with
		// its own control point so the faces stay flat, and each control point's joint weights.
		struct Body
		{
			std::vector<Point> Points;
			std::vector<std::array<int, 4>> Faces;
			// Per control point: up to two (joint, weight) pairs; the second joint is -1 when unused.
			std::vector<std::array<int, 2>> Influences;
			std::vector<std::array<double, 2>> Weights;
		};

		Body CreateBody()
		{
			Body body;
			const auto worlds = RestWorlds();
			for (int joint = 0; joint < JointCount; ++joint)
			{
				const auto& low = Joints[joint].BoxMin;
				const auto& high = Joints[joint].BoxMax;
				const auto corner = [&](int x, int y, int z) { return Point{ x ? high.X : low.X, y ? high.Y : low.Y, z ? high.Z : low.Z }; };
				const std::array<std::array<int, 3>, 4> faces[] = {
					{ { { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 }, { 1, 0, 1 } } }, { { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 } } },
					{ { { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 0 } } }, { { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 0, 0, 1 } } },
					{ { { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } } }, { { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 0, 0 } } } };
				int blendWith = -1;
				for (const auto& pair : BlendedJoints)
					if (pair[0] == joint)
						blendWith = pair[1];
				for (const auto& face : faces)
				{
					std::array<int, 4> polygon{};
					for (int index = 0; index < 4; ++index)
					{
						const auto& at = face[static_cast<std::size_t>(index)];
						polygon[static_cast<std::size_t>(index)] = static_cast<int>(body.Points.size());
						body.Points.push_back(Transform(worlds[static_cast<std::size_t>(joint)], corner(at[0], at[1], at[2])));
						const bool top = at[1] == 1 && blendWith >= 0;
						body.Influences.push_back({ joint, top ? blendWith : -1 });
						body.Weights.push_back({ top ? 0.5 : 1.0, top ? 0.5 : 0.0 });
					}
					body.Faces.push_back(polygon);
				}
			}
			return body;
		}

		std::ostringstream ClassicStream()
		{
			std::ostringstream out;
			out.imbue(std::locale::classic());
			out.precision(10);
			return out;
		}

		template<typename Value>
		void WriteFbxArray(std::ostringstream& out, const char* name, const std::vector<Value>& values, const char* indent = "\t\t")
		{
			out << indent << name << ": *" << values.size() << " {\n" << indent << "\ta: ";
			for (std::size_t index = 0; index < values.size(); ++index)
				out << (index ? "," : "") << values[index];
			out << "\n" << indent << "}\n";
		}

		std::vector<double> MatrixValues(const Matrix& matrix)
		{
			return { matrix.begin(), matrix.end() };
		}

		struct FbxWriter
		{
			std::ostringstream Out = ClassicStream();
			std::vector<std::string> Connections;
			std::int64_t NextId = 1000;

			std::int64_t Id()
			{
				return NextId++;
			}

			void Connect(std::int64_t child, std::int64_t parent, const char* property = nullptr)
			{
				Connections.push_back(property ? std::format("\tC: \"OP\",{},{},\"{}\"\n", child, parent, property)
					: std::format("\tC: \"OO\",{},{}\n", child, parent));
			}
		};

		void WriteFbxSkeleton(FbxWriter& fbx, std::vector<std::int64_t>& models)
		{
			for (const auto& joint : Joints)
			{
				const auto model = fbx.Id();
				const auto attribute = fbx.Id();
				models.push_back(model);
				fbx.Out << "\tNodeAttribute: " << attribute << ", \"NodeAttribute::" << joint.Name << "\", \"LimbNode\" {\n"
					"\t\tTypeFlags: \"Skeleton\"\n\t}\n"
					"\tModel: " << model << ", \"Model::" << joint.Name << "\", \"LimbNode\" {\n\t\tVersion: 232\n"
					"\t\tProperties70:  {\n"
					"\t\t\tP: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\"," << joint.Translation.X << ',' << joint.Translation.Y
					<< ',' << joint.Translation.Z << "\n"
					"\t\t\tP: \"Lcl Rotation\", \"Lcl Rotation\", \"\", \"A\"," << joint.Rotation.X << ',' << joint.Rotation.Y << ','
					<< joint.Rotation.Z << "\n\t\t}\n\t}\n";
				fbx.Connect(attribute, model);
				fbx.Connect(model, joint.Parent < 0 ? 0 : models[static_cast<std::size_t>(joint.Parent)]);
			}
		}

		void WriteFbxSkin(FbxWriter& fbx, const Body& body, std::int64_t geometry, const std::vector<std::int64_t>& models)
		{
			const auto skin = fbx.Id();
			fbx.Out << "\tDeformer: " << skin << ", \"Deformer::Skin\", \"Skin\" {\n\t\tVersion: 101\n\t\tLink_DeformAcuracy: 50\n\t}\n";
			fbx.Connect(skin, geometry);
			const auto worlds = RestWorlds();
			for (int joint = 0; joint < JointCount; ++joint)
			{
				std::vector<int> indexes;
				std::vector<double> weights;
				for (std::size_t point = 0; point < body.Points.size(); ++point)
					for (std::size_t slot = 0; slot < 2; ++slot)
						if (body.Influences[point][slot] == joint)
						{
							indexes.push_back(static_cast<int>(point));
							weights.push_back(body.Weights[point][slot]);
						}
				const auto cluster = fbx.Id();
				fbx.Out << "\tDeformer: " << cluster << ", \"SubDeformer::" << Joints[joint].Name << "\", \"Cluster\" {\n"
					"\t\tVersion: 100\n";
				WriteFbxArray(fbx.Out, "Indexes", indexes);
				WriteFbxArray(fbx.Out, "Weights", weights);
				// The mesh sits at the model's root, so its matrix to the bone is the bone's inverse bind matrix.
				WriteFbxArray(fbx.Out, "Transform", MatrixValues(InverseRigid(worlds[static_cast<std::size_t>(joint)])));
				WriteFbxArray(fbx.Out, "TransformLink", MatrixValues(worlds[static_cast<std::size_t>(joint)]));
				fbx.Out << "\t}\n";
				fbx.Connect(cluster, skin);
				fbx.Connect(models[static_cast<std::size_t>(joint)], cluster);
			}
		}

		void WriteFbxCurve(FbxWriter& fbx, const ClipSpec& clip, const ChannelSpec& channel, std::int64_t node)
		{
			const int keys = static_cast<int>(clip.Duration * KeyRate) + 1;
			std::vector<std::int64_t> times;
			std::vector<double> values;
			for (int key = 0; key < keys; ++key)
			{
				times.push_back(key * (FbxTicksPerSecond / KeyRate));
				values.push_back(channel.Value(static_cast<double>(key) / KeyRate));
			}
			const auto curve = fbx.Id();
			fbx.Out << "\tAnimationCurve: " << curve << ", \"AnimCurve::\", \"\" {\n\t\tDefault: 0\n\t\tKeyVer: 4009\n";
			WriteFbxArray(fbx.Out, "KeyTime", times);
			WriteFbxArray(fbx.Out, "KeyValueFloat", values);
			// One run of keys, all linear (FBX's eInterpolationLinear).
			WriteFbxArray(fbx.Out, "KeyAttrFlags", std::vector<int>{ 4 });
			WriteFbxArray(fbx.Out, "KeyAttrDataFloat", std::vector<int>{ 0, 0, 0, 0 });
			WriteFbxArray(fbx.Out, "KeyAttrRefCount", std::vector<int>{ keys });
			fbx.Out << "\t}\n";
			fbx.Connect(curve, node, channel.Axis == 0 ? "d|X" : channel.Axis == 1 ? "d|Y" : "d|Z");
		}

		void WriteFbxClip(FbxWriter& fbx, const ClipSpec& clip, const std::vector<std::int64_t>& models)
		{
			const auto stack = fbx.Id();
			const auto layer = fbx.Id();
			const auto stop = static_cast<std::int64_t>(clip.Duration * KeyRate) * (FbxTicksPerSecond / KeyRate);
			fbx.Out << "\tAnimationStack: " << stack << ", \"AnimStack::" << clip.Name << "\", \"\" {\n\t\tProperties70:  {\n"
				"\t\t\tP: \"LocalStart\", \"KTime\", \"Time\", \"\",0\n\t\t\tP: \"LocalStop\", \"KTime\", \"Time\", \"\"," << stop << "\n"
				"\t\t\tP: \"ReferenceStart\", \"KTime\", \"Time\", \"\",0\n\t\t\tP: \"ReferenceStop\", \"KTime\", \"Time\", \"\"," << stop << "\n"
				"\t\t}\n\t}\n\tAnimationLayer: " << layer << ", \"AnimLayer::BaseLayer\", \"\" {\n\t}\n";
			fbx.Connect(layer, stack);
			for (int joint = 0; joint < JointCount; ++joint)
				for (const bool rotation : { false, true })
				{
					std::vector<const ChannelSpec*> channels;
					for (const auto& channel : clip.Channels)
						if (channel.Joint == joint && channel.Rotation == rotation)
							channels.push_back(&channel);
					if (channels.empty())
						continue;
					// The curve node holds the rest values of the components no curve animates.
					const auto& rest = rotation ? Joints[joint].Rotation : Joints[joint].Translation;
					const auto node = fbx.Id();
					fbx.Out << "\tAnimationCurveNode: " << node << ", \"AnimCurveNode::" << (rotation ? "R" : "T") << "\", \"\" {\n"
						"\t\tProperties70:  {\n";
					for (int axis = 0; axis < 3; ++axis)
						fbx.Out << "\t\t\tP: \"d|" << "XYZ"[axis] << "\", \"Number\", \"\", \"A\"," << Component(rest, axis) << "\n";
					fbx.Out << "\t\t}\n\t}\n";
					fbx.Connect(node, layer);
					fbx.Connect(node, models[static_cast<std::size_t>(joint)], rotation ? "Lcl Rotation" : "Lcl Translation");
					for (const auto* channel : channels)
						WriteFbxCurve(fbx, clip, *channel, node);
				}
		}

		// glTF's binary data, one buffer view per accessor.
		struct GltfBuffer
		{
			std::vector<std::uint8_t> Bytes;
			std::ostringstream Views = ClassicStream();
			std::ostringstream Accessors = ClassicStream();
			int Count = 0;

			template<typename Value>
			int Add(const std::vector<Value>& values, int componentType, const char* type, std::size_t count,
				const std::string& extra = {})
			{
				while (Bytes.size() % 4 != 0)
					Bytes.push_back(0);
				const auto offset = Bytes.size();
				Bytes.resize(offset + values.size() * sizeof(Value));
				std::memcpy(Bytes.data() + offset, values.data(), values.size() * sizeof(Value));
				Views << (Count ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << offset << ",\"byteLength\":"
					<< values.size() * sizeof(Value) << "}";
				Accessors << (Count ? "," : "") << "{\"bufferView\":" << Count << ",\"componentType\":" << componentType
					<< ",\"count\":" << count << ",\"type\":\"" << type << "\"" << extra << "}";
				return Count++;
			}
		};

		constexpr int GltfFloat = 5126, GltfUnsignedByte = 5121, GltfUnsignedShort = 5123;

		std::array<double, 4> Quaternion(const Point& degrees)
		{
			const auto half = [](double angle) { return angle * Pi / 360; };
			const double cx = std::cos(half(degrees.X)), sx = std::sin(half(degrees.X));
			const double cy = std::cos(half(degrees.Y)), sy = std::sin(half(degrees.Y));
			const double cz = std::cos(half(degrees.Z)), sz = std::sin(half(degrees.Z));
			// qz * qy * qx, the same rotation as Rz * Ry * Rx.
			return { sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz, cx * cy * sz - sx * sy * cz,
				cx * cy * cz + sx * sy * sz };
		}

		std::string Base64(const std::vector<std::uint8_t>& bytes)
		{
			constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string text;
			for (std::size_t index = 0; index < bytes.size(); index += 3)
			{
				const std::uint32_t value = (bytes[index] << 16) | (index + 1 < bytes.size() ? bytes[index + 1] << 8 : 0) |
					(index + 2 < bytes.size() ? bytes[index + 2] : 0);
				text += Alphabet[(value >> 18) & 63];
				text += Alphabet[(value >> 12) & 63];
				text += index + 1 < bytes.size() ? Alphabet[(value >> 6) & 63] : '=';
				text += index + 2 < bytes.size() ? Alphabet[value & 63] : '=';
			}
			return text;
		}

		// The body as one skinned primitive: positions in metres, four joints and weights per vertex, triangles.
		int WriteGltfMesh(GltfBuffer& buffer, std::ostringstream& attributes)
		{
			const auto body = CreateBody();
			std::vector<float> positions;
			std::vector<std::uint8_t> joints;
			std::vector<float> weights;
			Point low{ 1e9, 1e9, 1e9 }, high{ -1e9, -1e9, -1e9 };
			for (std::size_t point = 0; point < body.Points.size(); ++point)
			{
				const auto& p = body.Points[point];
				for (int axis = 0; axis < 3; ++axis)
				{
					const double value = Component(p, axis) * MetresPerCentimetre;
					positions.push_back(static_cast<float>(value));
					SetComponent(low, axis, std::min(Component(low, axis), static_cast<double>(static_cast<float>(value))));
					SetComponent(high, axis, std::max(Component(high, axis), static_cast<double>(static_cast<float>(value))));
				}
				for (std::size_t slot = 0; slot < 2; ++slot)
				{
					joints.push_back(static_cast<std::uint8_t>(std::max(body.Influences[point][slot], 0)));
					weights.push_back(static_cast<float>(body.Weights[point][slot]));
				}
				joints.insert(joints.end(), { 0, 0 });
				weights.insert(weights.end(), { 0.0f, 0.0f });
			}
			std::vector<std::uint16_t> indices;
			for (const auto& face : body.Faces)
				for (const int corner : { 0, 1, 2, 0, 2, 3 })
					indices.push_back(static_cast<std::uint16_t>(face[static_cast<std::size_t>(corner)]));
			const auto count = body.Points.size();
			const auto bounds = std::format(",\"min\":[{:.9g},{:.9g},{:.9g}],\"max\":[{:.9g},{:.9g},{:.9g}]", low.X, low.Y, low.Z,
				high.X, high.Y, high.Z);
			attributes << "{\"POSITION\":" << buffer.Add(positions, GltfFloat, "VEC3", count, bounds)
				<< ",\"JOINTS_0\":" << buffer.Add(joints, GltfUnsignedByte, "VEC4", count)
				<< ",\"WEIGHTS_0\":" << buffer.Add(weights, GltfFloat, "VEC4", count) << "}";
			return buffer.Add(indices, GltfUnsignedShort, "SCALAR", indices.size());
		}

		std::string WriteGltfAnimation(GltfBuffer& buffer, const ClipSpec& clip)
		{
			const int keys = static_cast<int>(clip.Duration * KeyRate) + 1;
			std::vector<float> times;
			for (int key = 0; key < keys; ++key)
				times.push_back(static_cast<float>(key) / KeyRate);
			const auto input = buffer.Add(times, GltfFloat, "SCALAR", times.size(),
				std::format(",\"min\":[0],\"max\":[{:.9g}]", times.back()));
			auto samplers = ClassicStream(), channels = ClassicStream();
			int sampler = 0;
			for (int joint = 0; joint < JointCount; ++joint)
				for (const bool rotation : { false, true })
				{
					bool animated = false;
					for (const auto& channel : clip.Channels)
						animated = animated || (channel.Joint == joint && channel.Rotation == rotation);
					if (!animated)
						continue;
					std::vector<float> values;
					for (int key = 0; key < keys; ++key)
					{
						const auto pose = PoseAt(clip, joint, static_cast<double>(key) / KeyRate);
						if (rotation)
							for (const double value : Quaternion(pose.Rotation))
								values.push_back(static_cast<float>(value));
						else
							for (int axis = 0; axis < 3; ++axis)
								values.push_back(static_cast<float>(Component(pose.Translation, axis) * MetresPerCentimetre));
					}
					const auto output = buffer.Add(values, GltfFloat, rotation ? "VEC4" : "VEC3", static_cast<std::size_t>(keys));
					samplers << (sampler ? "," : "") << "{\"input\":" << input << ",\"output\":" << output << ",\"interpolation\":\"LINEAR\"}";
					channels << (sampler ? "," : "") << "{\"sampler\":" << sampler << ",\"target\":{\"node\":" << joint
						<< ",\"path\":\"" << (rotation ? "rotation" : "translation") << "\"}}";
					++sampler;
				}
			return std::format("{{\"name\":\"{}\",\"samplers\":[{}],\"channels\":[{}]}}", clip.Name, samplers.str(), channels.str());
		}
	}

	std::string CreateWalkerFbx()
	{
		FbxWriter fbx;
		fbx.Out << "; FBX 7.4.0 project file\n"
			"; Generated by SamplesTool create-walker-model (docs/SkeletalAnimationDesign.md, A1).\n"
			"FBXHeaderExtension:  {\n\tFBXHeaderVersion: 1003\n\tFBXVersion: 7400\n}\n"
			"GlobalSettings:  {\n\tVersion: 1000\n\tProperties70:  {\n"
			"\t\tP: \"UpAxis\", \"int\", \"Integer\", \"\",1\n\t\tP: \"UpAxisSign\", \"int\", \"Integer\", \"\",1\n"
			"\t\tP: \"FrontAxis\", \"int\", \"Integer\", \"\",2\n\t\tP: \"FrontAxisSign\", \"int\", \"Integer\", \"\",1\n"
			"\t\tP: \"CoordAxis\", \"int\", \"Integer\", \"\",0\n\t\tP: \"CoordAxisSign\", \"int\", \"Integer\", \"\",1\n"
			"\t\tP: \"UnitScaleFactor\", \"double\", \"Number\", \"\",1\n\t}\n}\nObjects:  {\n";
		const auto body = CreateBody();
		const auto geometry = fbx.Id();
		const auto mesh = fbx.Id();
		std::vector<double> vertices;
		for (const auto& point : body.Points)
			vertices.insert(vertices.end(), { point.X, point.Y, point.Z });
		std::vector<int> polygons;
		for (const auto& face : body.Faces)
			// FBX ends a polygon with the bitwise complement of its last index.
			polygons.insert(polygons.end(), { face[0], face[1], face[2], ~face[3] });
		fbx.Out << "\tGeometry: " << geometry << ", \"Geometry::Body\", \"Mesh\" {\n";
		WriteFbxArray(fbx.Out, "Vertices", vertices);
		WriteFbxArray(fbx.Out, "PolygonVertexIndex", polygons);
		fbx.Out << "\t\tGeometryVersion: 124\n\t}\n\tModel: " << mesh << ", \"Model::Body\", \"Mesh\" {\n\t\tVersion: 232\n\t}\n";
		fbx.Connect(geometry, mesh);
		fbx.Connect(mesh, 0);
		std::vector<std::int64_t> models;
		WriteFbxSkeleton(fbx, models);
		WriteFbxSkin(fbx, body, geometry, models);
		for (const auto& clip : Clips())
			WriteFbxClip(fbx, clip, models);
		fbx.Out << "}\nConnections:  {\n";
		for (const auto& connection : fbx.Connections)
			fbx.Out << connection;
		fbx.Out << "}\n";
		return fbx.Out.str();
	}

	std::string CreateWalkerGltf()
	{
		GltfBuffer buffer;
		auto attributes = ClassicStream();
		const auto indices = WriteGltfMesh(buffer, attributes);
		std::vector<float> inverseBinds;
		for (const auto& world : RestWorlds())
		{
			auto inverse = InverseRigid(world);
			for (int row = 0; row < 3; ++row)
				inverse[12 + row] *= MetresPerCentimetre;
			for (const auto value : inverse)
				inverseBinds.push_back(static_cast<float>(value));
		}
		const auto binds = buffer.Add(inverseBinds, GltfFloat, "MAT4", static_cast<std::size_t>(JointCount));
		std::string animations;
		for (const auto& clip : Clips())
			animations += (animations.empty() ? "" : ",") + WriteGltfAnimation(buffer, clip);
		auto nodes = ClassicStream();
		std::string jointList;
		for (int joint = 0; joint < JointCount; ++joint)
		{
			const auto& spec = Joints[joint];
			const auto rotation = Quaternion(spec.Rotation);
			std::string children;
			for (int child = 0; child < JointCount; ++child)
				if (Joints[child].Parent == joint)
					children += (children.empty() ? "" : ",") + std::to_string(child);
			nodes << std::format("{{\"name\":\"{}\",\"translation\":[{:.9g},{:.9g},{:.9g}],\"rotation\":[{:.9g},{:.9g},{:.9g},{:.9g}]{}}},",
				spec.Name, spec.Translation.X * MetresPerCentimetre, spec.Translation.Y * MetresPerCentimetre,
				spec.Translation.Z * MetresPerCentimetre, rotation[0], rotation[1], rotation[2], rotation[3],
				children.empty() ? "" : ",\"children\":[" + children + "]");
			jointList += (joint ? "," : "") + std::to_string(joint);
		}
		nodes << "{\"name\":\"Body\",\"mesh\":0,\"skin\":0}";
		return std::format("{{\"asset\":{{\"version\":\"2.0\",\"generator\":\"SamplesTool create-walker-model "
			"(docs/SkeletalAnimationDesign.md, A1)\"}},\"scene\":0,\"scenes\":[{{\"nodes\":[0,{}]}}],\"nodes\":[{}],"
			"\"meshes\":[{{\"name\":\"Body\",\"primitives\":[{{\"attributes\":{},\"indices\":{}}}]}}],"
			"\"skins\":[{{\"joints\":[{}],\"inverseBindMatrices\":{},\"skeleton\":0}}],\"animations\":[{}],"
			"\"buffers\":[{{\"byteLength\":{},\"uri\":\"data:application/octet-stream;base64,{}\"}}],"
			"\"bufferViews\":[{}],\"accessors\":[{}]}}\n", JointCount, nodes.str(), attributes.str(), indices, jointList, binds,
			animations, buffer.Bytes.size(), Base64(buffer.Bytes), buffer.Views.str(), buffer.Accessors.str());
	}
}
