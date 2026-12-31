#include "Assets/ModelFile.hpp"

#include "Assets/AssetKinds.hpp"
#include "Assets/FbxMesh.hpp"
#include "Assets/GltfModel.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		bool IsGltf(const std::filesystem::path& path)
		{
			const auto extension = LowercaseExtension(path);
			return extension == ".gltf" || extension == ".glb";
		}
	}

	std::string MergedPartPath(std::int32_t material)
	{
		return material < 0 ? std::string("#material/none") : "#material/" + std::to_string(material);
	}

	std::vector<std::int32_t> PartMaterials(std::span<const ModelFileNode> nodes)
	{
		std::vector<std::int32_t> materials;
		for (const auto& node : nodes)
			if (node.Mesh && std::find(materials.begin(), materials.end(), node.Material) == materials.end())
				materials.push_back(node.Material);
		std::sort(materials.begin(), materials.end());
		return materials;
	}

	std::vector<std::byte> ReadModelBytes(const std::filesystem::path& path)
	{
		return Files::ReadBinary(path, MaxModelFileBytes);
	}

	ModelMesh DecodeModelMesh(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view part)
	{
		return IsGltf(path) ? DecodeGltfMesh(bytes, path, part) : DecodeFbxMesh(bytes, path, part);
	}

	std::vector<ModelFileNode> ReadModelNodes(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ReadGltfNodes(bytes, path) : ReadFbxNodes(bytes, path);
	}

	std::vector<std::string> ListModelParts(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ListGltfParts(bytes, path) : ListFbxParts(bytes, path);
	}

	bool IsModelFile(const std::filesystem::path& path)
	{
		return IsGltf(path) || LowercaseExtension(path) == ".fbx";
	}

	std::vector<std::filesystem::path> ListModelBuffers(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ListGltfBuffers(bytes, path) : std::vector<std::filesystem::path>{};
	}

	ModelSkeleton ReadModelSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ReadGltfSkeleton(bytes, path) : ReadFbxSkeleton(bytes, path);
	}

	std::vector<std::string> ListModelClips(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return IsGltf(path) ? ListGltfClips(bytes, path) : ListFbxClips(bytes, path);
	}

	ModelClip DecodeModelClip(std::span<const std::byte> bytes, const std::filesystem::path& path, std::string_view name)
	{
		return IsGltf(path) ? DecodeGltfClip(bytes, path, name) : DecodeFbxClip(bytes, path, name);
	}

	std::vector<std::string> NameClips(std::span<const std::string> names)
	{
		std::vector<std::string> result;
		std::map<std::string, std::uint32_t> seen;
		for (const auto& name : names)
		{
			std::string escaped;
			for (const char character : name)
			{
				if (character == '#' || character == '\\')
					escaped += '\\';
				escaped += character;
			}
			if (escaped.empty())
				escaped = "(unnamed)";
			if (const auto repeat = ++seen[escaped]; repeat > 1)
				escaped += '#' + std::to_string(repeat);
			result.push_back(std::move(escaped));
		}
		return result;
	}

	std::uint32_t ClipFrameCount(double duration) noexcept
	{
		// A clip whose length is a whole number of frames, give or take rounding, ends on its last whole frame.
		constexpr double Rounding = 1.0e-4;
		return static_cast<std::uint32_t>(std::ceil(std::max(duration, 0.0) * ClipSampleRate - Rounding)) + 1;
	}

	double ClipFrameTime(std::uint32_t frame, std::uint32_t frameCount, double duration) noexcept
	{
		return frame + 1 >= frameCount ? std::max(duration, 0.0) : frame / static_cast<double>(ClipSampleRate);
	}

	Mat4 JointPoseMatrix(const JointPose& pose) noexcept
	{
		const auto [x, y, z, w] = pose.Rotation;
		Mat4 result = Mat4::Identity();
		const Vec3 columns[3] = {
			{ 1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w) },
			{ 2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w) },
			{ 2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y) } };
		const float scale[3] = { pose.Scale.X, pose.Scale.Y, pose.Scale.Z };
		for (std::size_t column = 0; column < 3; ++column)
		{
			result(0, column) = columns[column].X * scale[column];
			result(1, column) = columns[column].Y * scale[column];
			result(2, column) = columns[column].Z * scale[column];
		}
		result(0, 3) = pose.Position.X;
		result(1, 3) = pose.Position.Y;
		result(2, 3) = pose.Position.Z;
		return result;
	}

	std::optional<SkinVertex> PackSkinWeights(std::span<const SkinInfluence> influences)
	{
		std::array<SkinInfluence, MaxSkinInfluences> kept{};
		std::size_t count = 0;
		for (const auto& influence : influences)
		{
			if (!std::isfinite(influence.Weight) || influence.Weight <= 0.0f)
				continue;
			// Insertion into the largest few, largest first; a later equal weight does not displace an earlier one.
			std::size_t at = count;
			while (at > 0 && kept[at - 1].Weight < influence.Weight)
				--at;
			if (at >= MaxSkinInfluences)
				continue;
			for (std::size_t move = std::min(count, MaxSkinInfluences - 1); move > at; --move)
				kept[move] = kept[move - 1];
			kept[at] = influence;
			count = std::min(count + 1, MaxSkinInfluences);
		}
		if (count == 0)
			return std::nullopt;
		double total = 0.0;
		for (std::size_t index = 0; index < count; ++index)
			total += kept[index].Weight;
		// Rounded down, then the units left over go to the largest remainders, so the weights sum to exactly 255.
		SkinVertex result;
		std::array<double, MaxSkinInfluences> remainder{};
		int assigned = 0;
		for (std::size_t index = 0; index < count; ++index)
		{
			const double share = kept[index].Weight / total * 255.0;
			const auto whole = static_cast<int>(std::floor(share));
			result.Joints[index] = static_cast<std::uint8_t>(kept[index].Entry);
			result.Weights[index] = static_cast<std::uint8_t>(whole);
			remainder[index] = share - whole;
			assigned += whole;
		}
		for (; assigned < 255; ++assigned)
		{
			std::size_t best = 0;
			for (std::size_t index = 1; index < count; ++index)
				if (remainder[index] > remainder[best])
					best = index;
			++result.Weights[best];
			remainder[best] = -1.0;
		}
		return result;
	}

	bool SameBind(const Mat4& left, const Mat4& right) noexcept
	{
		// Inverse bind matrices of one joint that differ by less than this (in matrix entries, about 0.1 mm of
		// translation) are rounding: the meshes were bound alike and share a palette entry.
		constexpr float Tolerance = 1.0e-4f;
		float difference = 0.0f;
		for (std::size_t column = 0; column < 4; ++column)
			for (std::size_t row = 0; row < 4; ++row)
				difference = std::max(difference, std::abs(left(row, column) - right(row, column)));
		return difference <= Tolerance;
	}

	std::uint32_t SkinPaletteBuilder::Add(std::uint32_t joint, std::string_view jointPath, const Mat4& inverseBind,
		const std::filesystem::path& path)
	{
		for (std::size_t index = 0; index < m_Palette.size(); ++index)
		{
			if (m_Palette[index].Joint != joint)
				continue;
			if (SameBind(m_Palette[index].InverseBind, inverseBind))
				return static_cast<std::uint32_t>(index);
		}
		if (m_Palette.size() >= MaxSkinPalette)
			throw std::runtime_error("Cannot import model " + PathToUtf8(path) + ": one mesh is bound to more than " +
				std::to_string(MaxSkinPalette) + " joints");
		m_Palette.push_back({ joint, inverseBind, std::string(jointPath) });
		return static_cast<std::uint32_t>(m_Palette.size() - 1);
	}

	std::vector<SkinJoint> SkinPaletteBuilder::Take(std::span<SkinVertex> skin)
	{
		std::vector<bool> used(m_Palette.size());
		for (const auto& vertex : skin)
			for (std::size_t slot = 0; slot < MaxSkinInfluences; ++slot)
				if (vertex.Weights[slot] != 0)
					used.at(vertex.Joints[slot]) = true;
		std::vector<SkinJoint> kept;
		std::vector<std::uint8_t> places(m_Palette.size());
		for (std::size_t entry = 0; entry < m_Palette.size(); ++entry)
			if (used[entry])
			{
				places[entry] = static_cast<std::uint8_t>(kept.size());
				kept.push_back(std::move(m_Palette[entry]));
			}
		m_Palette.clear();
		// An unweighted slot names no entry in particular; 0 keeps equal vertices equal.
		for (auto& vertex : skin)
			for (std::size_t slot = 0; slot < MaxSkinInfluences; ++slot)
				vertex.Joints[slot] = vertex.Weights[slot] != 0 ? places[vertex.Joints[slot]] : std::uint8_t{ 0 };
		return kept;
	}
}
