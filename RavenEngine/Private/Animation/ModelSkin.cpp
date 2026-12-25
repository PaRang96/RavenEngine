#include "Animation/ModelSkin.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace Raven
{
	namespace
	{
		// An axis-aligned box that starts empty.
		struct Box
		{
			std::array<float, 3> Min{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
				std::numeric_limits<float>::max() };
			std::array<float, 3> Max{ std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
				std::numeric_limits<float>::lowest() };

			bool IsEmpty() const noexcept { return Min[0] > Max[0]; }
			void Add(std::size_t axis, float low, float high) noexcept
			{
				Min[axis] = std::min(Min[axis], low);
				Max[axis] = std::max(Max[axis], high);
			}
			MeshBounds ToBounds() const noexcept
			{
				if (IsEmpty())
					return { {}, { -1.0f, -1.0f, -1.0f } };
				return { { (Min[0] + Max[0]) * 0.5f, (Min[1] + Max[1]) * 0.5f, (Min[2] + Max[2]) * 0.5f },
					{ (Max[0] - Min[0]) * 0.5f, (Max[1] - Min[1]) * 0.5f, (Max[2] - Min[2]) * 0.5f } };
			}
		};
	}

	ModelSkin MakeModelSkin(const ModelMesh& mesh)
	{
		if (mesh.Skin.size() != mesh.Vertices.size() || mesh.Palette.empty())
			throw std::invalid_argument("A skinned mesh needs influences for every vertex and a palette");
		std::vector<Box> boxes(mesh.Palette.size());
		for (std::size_t vertex = 0; vertex < mesh.Skin.size(); ++vertex)
			for (std::size_t slot = 0; slot < MaxSkinInfluences; ++slot)
			{
				if (mesh.Skin[vertex].Weights[slot] == 0)
					continue;
				auto& box = boxes.at(mesh.Skin[vertex].Joints[slot]);
				for (std::size_t axis = 0; axis < 3; ++axis)
					box.Add(axis, mesh.Vertices[vertex].Position[axis], mesh.Vertices[vertex].Position[axis]);
			}
		ModelSkin skin;
		skin.Palette = mesh.Palette;
		skin.Reach.reserve(boxes.size());
		for (const auto& box : boxes)
			skin.Reach.push_back(box.ToBounds());
		skin.Lods.push_back({ 0.0f, static_cast<std::uint32_t>(mesh.Vertices.size()) });
		for (const auto& lod : mesh.Lods)
			skin.Lods.push_back({ lod.Error, lod.VertexCount });
		return skin;
	}

	std::expected<SkinBinding, std::string> BindSkin(const ModelSkeleton& skeleton, const ModelSkin& skin)
	{
		std::unordered_map<std::string_view, std::uint16_t> joints;
		for (std::size_t joint = 0; joint < skeleton.Joints.size(); ++joint)
			joints.emplace(skeleton.Joints[joint].Path, static_cast<std::uint16_t>(joint));
		SkinBinding binding;
		binding.Targets.reserve(skin.Palette.size());
		for (const auto& entry : skin.Palette)
		{
			const auto found = joints.find(entry.Path);
			if (found == joints.end())
				return std::unexpected(std::format("a mesh is bound to joint \"{}\", which the character's skeleton does "
					"not have", entry.Path));
			binding.Targets.push_back(found->second);
		}
		return binding;
	}

	MeshBounds PoseSkin(const ModelSkin& skin, const SkinBinding& binding, std::span<const Mat4> joints,
		const Mat4& modelToMesh, std::span<SkinMatrix> matrices) noexcept
	{
		Box box;
		const auto count = std::min({ skin.Palette.size(), binding.Targets.size(), matrices.size() });
		for (std::size_t entry = 0; entry < count; ++entry)
		{
			const Mat4 matrix = modelToMesh * (joints[binding.Targets[entry]] * skin.Palette[entry].InverseBind);
			const auto& reach = skin.Reach[entry];
			for (std::size_t row = 0; row < 3; ++row)
			{
				matrices[entry].Rows[row] = { matrix(row, 0), matrix(row, 1), matrix(row, 2), matrix(row, 3) };
				if (reach.HalfExtent.X < 0.0f)
					continue;
				const float center = matrix(row, 0) * reach.Center.X + matrix(row, 1) * reach.Center.Y +
					matrix(row, 2) * reach.Center.Z + matrix(row, 3);
				const float extent = std::abs(matrix(row, 0)) * reach.HalfExtent.X +
					std::abs(matrix(row, 1)) * reach.HalfExtent.Y + std::abs(matrix(row, 2)) * reach.HalfExtent.Z;
				box.Add(row, center - extent, center + extent);
			}
		}
		// Every vertex has weights, so some entry has a reach; an empty box would only come from an empty palette.
		return box.IsEmpty() ? MeshBounds{} : box.ToBounds();
	}
}
