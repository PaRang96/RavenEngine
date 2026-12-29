#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Renderer/SkinVertex.hpp"
#include "Renderer/SkinFrame.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace Raven
{
	// The skinned meshes of one frame by their entity (docs/CharactersDesign.md, CH5): where picking, the editor and the
	// bounds view find the pose a character was drawn in.
	class PosedSkins
	{
	public:
		struct Skin
		{
			ECS::Entity Entity;
			// SkinnedMesh::Bounds.
			MeshBounds Bounds;
			// One per entry of its mesh's palette.
			std::span<const SkinMatrix> Matrices;
		};

		// Borrows from `frame` until its next change, and does nothing for a frame it has already read.
		RAVEN_API void Read(const SkinFrame& frame);
		std::span<const Skin> GetSkins() const noexcept { return m_Skins; }
		// Null for an entity drawn as its mesh is stored.
		RAVEN_API const Skin* Find(ECS::Entity entity) const noexcept;

	private:
		static constexpr std::uint32_t NoSkin = 0xffffffffu;

		void Add(ECS::Entity entity, const MeshBounds& bounds, std::span<const SkinMatrix> matrices);

		std::uint64_t m_Number = 0;
		std::vector<Skin> m_Skins;
		// Per entity index its place in m_Skins.
		std::vector<std::uint32_t> m_PlaceOf;
	};

	// Whether `matrices` pose a mesh with this skin: a mesh that has just been reloaded may name other joints.
	RAVEN_API bool Fits(std::span<const SkinVertex> skin, std::span<const SkinMatrix> matrices) noexcept;
	// Where `matrices` hold the vertices, in the mesh entity's space, as Skinning.comp.hlsl does. They must fit.
	RAVEN_API void SkinPositions(std::span<const Vec3> vertices, std::span<const SkinVertex> skin,
		std::span<const SkinMatrix> matrices, std::vector<Vec3>& positions);
}
