#include "Renderer/PosedSkins.hpp"

#include "Raven/ECS/Registry.hpp"

#include <algorithm>

namespace Raven
{
	void PosedSkins::Add(ECS::Entity entity, const MeshBounds& bounds, std::span<const SkinMatrix> matrices)
	{
		if (matrices.empty())
			return;
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		if (index >= m_PlaceOf.size())
			m_PlaceOf.resize(index + 1, NoSkin);
		m_PlaceOf[index] = static_cast<std::uint32_t>(m_Skins.size());
		m_Skins.push_back({ entity, bounds, matrices });
	}

	void PosedSkins::Read(const SkinFrame& frame)
	{
		if (frame.Number != 0 && frame.Number == m_Number)
			return;
		m_Number = frame.Number;
		m_Skins.clear();
		std::ranges::fill(m_PlaceOf, NoSkin);
		const std::span<const SkinMatrix> matrices = frame.Matrices;
		for (const auto& mesh : frame.Meshes)
			Add(mesh.Entity, mesh.Bounds, matrices.subspan(mesh.FirstMatrix, mesh.MatrixCount));
		for (const auto& wearer : frame.Wearers)
			if (wearer.Skin != SkinWearer::NoSkin)
				Add(wearer.Entity, frame.Shared[wearer.Skin].Bounds, frame.Shared[wearer.Skin].Pose);
	}

	const PosedSkins::Skin* PosedSkins::Find(ECS::Entity entity) const noexcept
	{
		const auto index = ECS::Detail::EntityAccess::Index(entity);
		const auto place = index < m_PlaceOf.size() ? m_PlaceOf[index] : NoSkin;
		return place != NoSkin && m_Skins[place].Entity == entity ? &m_Skins[place] : nullptr;
	}

	bool Fits(std::span<const SkinVertex> skin, std::span<const SkinMatrix> matrices) noexcept
	{
		return !skin.empty() && std::ranges::all_of(skin, [&](const SkinVertex& vertex)
		{
			for (std::size_t slot = 0; slot < vertex.Joints.size(); ++slot)
				if (vertex.Weights[slot] != 0 && vertex.Joints[slot] >= matrices.size())
					return false;
			return true;
		});
	}

	void SkinPositions(std::span<const Vec3> vertices, std::span<const SkinVertex> skin, std::span<const SkinMatrix> matrices,
		std::vector<Vec3>& positions)
	{
		positions.resize(vertices.size());
		for (std::size_t index = 0; index < vertices.size(); ++index)
		{
			const auto& vertex = vertices[index];
			std::array<float, 3> moved{};
			for (std::size_t slot = 0; slot < skin[index].Joints.size(); ++slot)
			{
				if (skin[index].Weights[slot] == 0)
					continue;
				const float weight = static_cast<float>(skin[index].Weights[slot]) / 255.0f;
				const auto& rows = matrices[skin[index].Joints[slot]].Rows;
				for (std::size_t row = 0; row < 3; ++row)
					moved[row] += weight * (rows[row].X * vertex.X + rows[row].Y * vertex.Y + rows[row].Z * vertex.Z + rows[row].W);
			}
			positions[index] = { moved[0], moved[1], moved[2] };
		}
	}
}
