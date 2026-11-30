#include "Assets/MeshTangents.hpp"

#include <mikktspace.h>

#include <cmath>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		std::span<ColorVertex>& Vertices(const SMikkTSpaceContext* context)
		{
			return *static_cast<std::span<ColorVertex>*>(context->m_pUserData);
		}

		int FaceCount(const SMikkTSpaceContext* context)
		{
			return static_cast<int>(Vertices(context).size() / 3);
		}

		int VerticesOfFace(const SMikkTSpaceContext*, int)
		{
			return 3;
		}

		const ColorVertex& Corner(const SMikkTSpaceContext* context, int face, int corner)
		{
			return Vertices(context)[static_cast<std::size_t>(face) * 3 + static_cast<std::size_t>(corner)];
		}

		void Position(const SMikkTSpaceContext* context, float out[], int face, int corner)
		{
			const auto& vertex = Corner(context, face, corner);
			out[0] = vertex.Position[0];
			out[1] = vertex.Position[1];
			out[2] = vertex.Position[2];
		}

		void Normal(const SMikkTSpaceContext* context, float out[], int face, int corner)
		{
			const auto& vertex = Corner(context, face, corner);
			out[0] = vertex.Normal[0];
			out[1] = vertex.Normal[1];
			out[2] = vertex.Normal[2];
		}

		void TexCoord(const SMikkTSpaceContext* context, float out[], int face, int corner)
		{
			// The UVs as stored (top-left origin), as glTF's reference tangents use them.
			const auto& vertex = Corner(context, face, corner);
			out[0] = vertex.UV[0];
			out[1] = vertex.UV[1];
		}

		void SetTangent(const SMikkTSpaceContext* context, const float tangent[], float sign, int face, int corner)
		{
			auto& vertex = Vertices(context)[static_cast<std::size_t>(face) * 3 + static_cast<std::size_t>(corner)];
			vertex.Tangent[0] = tangent[0];
			vertex.Tangent[1] = tangent[1];
			vertex.Tangent[2] = tangent[2];
			vertex.Tangent[3] = sign < 0.0f ? -1.0f : 1.0f;
		}

		// Any unit vector perpendicular to the normal, for triangles MikkTSpace leaves untouched.
		void Perpendicular(ColorVertex& vertex)
		{
			const float nx = vertex.Normal[0], ny = vertex.Normal[1], nz = vertex.Normal[2];
			// cross(normal, +X), or cross(normal, +Y) when the normal is close to X.
			const bool nearX = std::abs(nx) >= 0.9f;
			const float tx = nearX ? -nz : 0.0f;
			const float ty = nearX ? 0.0f : nz;
			const float tz = nearX ? nx : -ny;
			const float length = std::sqrt(tx * tx + ty * ty + tz * tz);
			vertex.Tangent[0] = length > 0.0f ? tx / length : 1.0f;
			vertex.Tangent[1] = length > 0.0f ? ty / length : 0.0f;
			vertex.Tangent[2] = length > 0.0f ? tz / length : 0.0f;
			vertex.Tangent[3] = 1.0f;
		}
	}

	void GenerateTangents(std::span<ColorVertex> triangles)
	{
		if (triangles.size() % 3 != 0)
			throw std::invalid_argument("Tangents need whole triangles");
		// A zero tangent marks corners MikkTSpace did not reach.
		for (auto& vertex : triangles)
			vertex.Tangent[0] = vertex.Tangent[1] = vertex.Tangent[2] = 0.0f;
		SMikkTSpaceInterface callbacks{};
		callbacks.m_getNumFaces = FaceCount;
		callbacks.m_getNumVerticesOfFace = VerticesOfFace;
		callbacks.m_getPosition = Position;
		callbacks.m_getNormal = Normal;
		callbacks.m_getTexCoord = TexCoord;
		callbacks.m_setTSpaceBasic = SetTangent;
		SMikkTSpaceContext context{};
		context.m_pInterface = &callbacks;
		context.m_pUserData = &triangles;
		if (!triangles.empty() && genTangSpaceDefault(&context) == 0)
			throw std::runtime_error("MikkTSpace could not generate tangents");
		for (auto& vertex : triangles)
		{
			const float length = std::sqrt(vertex.Tangent[0] * vertex.Tangent[0] + vertex.Tangent[1] * vertex.Tangent[1] +
				vertex.Tangent[2] * vertex.Tangent[2]);
			if (!(length > 1.0e-6f) || !std::isfinite(length))
				Perpendicular(vertex);
		}
	}
}
