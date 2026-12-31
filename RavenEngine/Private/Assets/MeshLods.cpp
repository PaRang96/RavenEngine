#include "Assets/MeshLods.hpp"

#include "Assets/SurfaceDistance.hpp"
#include "Assets/VisibleSurface.hpp"
#include "Core/JobSystem.hpp"
#include "Renderer/QualityTiers.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <exception>
#include <stdexcept>
#include <span>
#include <tuple>
#include <utility>

namespace Raven
{
	namespace
	{
		// The smallest LOD aims for this many triangles; a mesh with fewer than twice as many has nothing to gain.
		constexpr std::size_t SmallestLodTriangles = 100;
		// Each LOD keeps between a third and a half of the triangles of the one before.
		constexpr double SmallestStep = 1.0 / 3.0;
		constexpr double LargestStep = 1.0 / 2.0;
		// A LOD that keeps more than this of the one before is not worth its draw, and ends the chain.
		constexpr double WorthwhileStep = 0.8;
		// A LOD may stray from the one before by this share of the mesh's size; each view decides where that is seen.
		constexpr float LargestError = 0.25f;

		// What a changed normal, texture coordinate or color costs beside a moved surface, for a change of 1 against a
		// move across the whole mesh (docs/CrowdsDesign.md, CR2 record). Texture coordinates weigh most: many models color
		// their parts from one small palette image, where a coordinate that slips a little shows another part's color.
		constexpr float NormalWeight = 0.05f;
		constexpr float TextureWeight = 4.0f;
		constexpr float ColorWeight = 0.5f;
		constexpr std::array<float, 8> AttributeWeights{ NormalWeight, NormalWeight, NormalWeight, TextureWeight, TextureWeight,
			ColorWeight, ColorWeight, ColorWeight };
		// Where LodSettings::Sizes counts: a LOD of this error in pixels at this height of the screen.
		constexpr float SettingsHeight = 1440.0f;
		constexpr float SettingsPixels = QualityTier{}.LodError;
		static_assert(std::tuple_size_v<decltype(LodSettings::Sizes)> == RAVEN_MESH_LODS - 1);

		using Attributes = std::array<float, AttributeWeights.size()>;

		std::vector<Attributes> ReadAttributes(std::span<const ColorVertex> vertices)
		{
			std::vector<Attributes> result;
			result.reserve(vertices.size());
			for (const auto& vertex : vertices)
				result.push_back({ vertex.Normal[0], vertex.Normal[1], vertex.Normal[2], vertex.UV[0], vertex.UV[1],
					vertex.Color[0], vertex.Color[1], vertex.Color[2] });
			return result;
		}

		// The share of its triangles each LOD keeps, so the last one reaches SmallestLodTriangles when it can.
		double StepFor(std::size_t triangles)
		{
			const double steps = RAVEN_MESH_LODS - 1;
			return std::clamp(std::pow(static_cast<double>(SmallestLodTriangles) / static_cast<double>(triangles), 1.0 / steps),
				SmallestStep, LargestStep);
		}

		void OrderTriangles(std::span<std::uint32_t> indices, std::size_t vertexCount)
		{
			const std::vector<std::uint32_t> source(indices.begin(), indices.end());
			meshopt_optimizeVertexCache(indices.data(), source.data(), source.size(), vertexCount);
		}

		// Numbers the vertices from the simplest LOD to the full mesh, so each LOD uses only the first of them.
		void OrderVertices(ModelMesh& mesh)
		{
			constexpr std::uint32_t Unplaced = 0xffffffffu;
			std::vector<std::uint32_t> places(mesh.Vertices.size(), Unplaced);
			std::uint32_t count = 0;
			const auto place = [&](std::span<std::uint32_t> indices)
			{
				for (auto& index : indices)
				{
					if (places[index] == Unplaced)
						places[index] = count++;
					index = places[index];
				}
			};
			for (std::size_t lod = mesh.Lods.size(); lod-- > 0;)
			{
				auto& entry = mesh.Lods[lod];
				place(std::span(mesh.LodIndices).subspan(entry.FirstIndex, entry.IndexCount));
				entry.VertexCount = count;
			}
			place(mesh.Indices);
			const auto move = [&](auto& values)
			{
				std::remove_reference_t<decltype(values)> moved(count);
				for (std::size_t vertex = 0; vertex < values.size(); ++vertex)
					if (places[vertex] != Unplaced)
						moved[places[vertex]] = values[vertex];
				values = std::move(moved);
			};
			move(mesh.Vertices);
			if (!mesh.Skin.empty())
				move(mesh.Skin);
		}

		// What the full mesh shows of itself. A character is seen from outside, so its LODs leave out what its outside
		// hides: simplified apart, a head comes through its helmet. Other meshes keep everything, since a building is also
		// lit and seen from within.
		std::vector<std::uint32_t> ShownTriangles(const ModelMesh& mesh, JobSystem* workers, std::stop_token stop)
		{
			return mesh.Skin.empty() ? mesh.Indices : KeepVisibleTriangles(mesh.Vertices, mesh.Indices, workers, stop);
		}

		// How far each LOD the artist made strays from the full mesh, either way, where the setting does not say where it
		// begins. Each LOD and each way is measured apart, on the workers when given.
		void MeasureLods(ModelMesh& mesh, const LodSettings& settings, JobSystem* workers, std::stop_token stop)
		{
			std::array<std::uint32_t, RAVEN_MESH_LODS - 1> measured{};
			std::uint32_t count = 0;
			for (std::uint32_t lod = 0; lod < mesh.Lods.size(); ++lod)
				if (!(settings.Sizes[lod] > 0.0f))
					measured[count++] = lod;
			if (count == 0)
				return;
			const auto shown = ShownTriangles(mesh, workers, stop);
			std::array<float, 2 * (RAVEN_MESH_LODS - 1)> distances{};
			std::exception_ptr failure;
			std::atomic_flag failed;
			const auto measure = [&](std::uint32_t index) noexcept
			{
				if (stop.stop_requested())
					return;
				const auto& entry = mesh.Lods[measured[index / 2]];
				const auto indices = std::span<const std::uint32_t>(mesh.LodIndices).subspan(entry.FirstIndex, entry.IndexCount);
				try
				{
					distances[index] = index % 2 == 0 ? StrayDistance(mesh.Vertices, indices, mesh.Indices)
						: StrayDistance(mesh.Vertices, shown, indices);
				}
				catch (...)
				{
					if (!failed.test_and_set())
						failure = std::current_exception();
				}
			};
			if (workers)
				workers->ParallelFor(count * 2, measure);
			else
				for (std::uint32_t index = 0; index < count * 2; ++index)
					measure(index);
			if (failure)
				std::rethrow_exception(failure);
			if (stop.stop_requested())
				throw std::runtime_error("Measuring the LODs was stopped");
			for (std::uint32_t index = 0; index < count; ++index)
				mesh.Lods[measured[index]].Error = std::max(distances[index * 2], distances[index * 2 + 1]);
		}

		// Turns the sizes the setting gives into the errors that switch there, and keeps each LOD's no smaller than the one
		// before, as the choice expects (Cull.comp.hlsl).
		void ApplySizes(ModelMesh& mesh, const LodSettings& settings)
		{
			std::array<float, 3> low{}, high{};
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const auto at = [&](std::uint32_t index) { return mesh.Vertices[index].Position[axis]; };
				const auto [least, most] = std::minmax_element(mesh.Indices.begin(), mesh.Indices.end(),
					[&](std::uint32_t left, std::uint32_t right) { return at(left) < at(right); });
				low[axis] = at(*least);
				high[axis] = at(*most);
			}
			const float side = std::max({ high[0] - low[0], high[1] - low[1], high[2] - low[2] });
			float before = 0.0f;
			for (std::size_t lod = 0; lod < mesh.Lods.size(); ++lod)
			{
				auto& error = mesh.Lods[lod].Error;
				if (settings.Sizes[lod] > 0.0f)
					error = SettingsPixels * side / (settings.Sizes[lod] * SettingsHeight);
				error = std::max(error, before);
				before = error;
			}
		}

		// The engine's own LODs.
		void SimplifyMesh(ModelMesh& mesh, JobSystem* workers, std::stop_token stop)
		{
			const std::size_t triangles = mesh.Indices.size() / 3;
			const auto attributes = ReadAttributes(mesh.Vertices);
			const auto* positions = mesh.Vertices.empty() ? nullptr : mesh.Vertices.front().Position;
			const double step = StepFor(std::max<std::size_t>(triangles, 1));
			std::vector<std::uint32_t> simpler(mesh.Indices.size());
			std::vector<std::uint32_t> before = triangles < SmallestLodTriangles * 2 ? mesh.Indices : ShownTriangles(mesh, workers, stop);
			const float size = triangles == 0 ? 0.0f : meshopt_simplifyScale(positions, mesh.Vertices.size(), sizeof(ColorVertex));
			float strayed = 0.0f;
			while (mesh.Lods.size() + 1 < RAVEN_MESH_LODS && before.size() / 3 >= SmallestLodTriangles * 2)
			{
				const auto target = std::max(static_cast<std::size_t>(static_cast<double>(before.size() / 3) * step),
					SmallestLodTriangles) * 3;
				float error = 0.0f;
				const auto count = meshopt_simplifyWithAttributes(simpler.data(), before.data(), before.size(), positions,
					mesh.Vertices.size(), sizeof(ColorVertex), attributes.front().data(), sizeof(Attributes),
					AttributeWeights.data(), AttributeWeights.size(), nullptr, target, LargestError,
					meshopt_SimplifyPermissive | meshopt_SimplifyPrune, &error);
				if (count == 0 || static_cast<double>(count) > static_cast<double>(before.size()) * WorthwhileStep)
					break;
				before.assign(simpler.begin(), simpler.begin() + static_cast<std::ptrdiff_t>(count));
				// The largest step so far: measured against the full mesh, it stays close to the real distance, which the sum
				// of the steps overstates.
				strayed = std::max(strayed, error * size);
				mesh.Lods.push_back({ static_cast<std::uint32_t>(mesh.LodIndices.size()), static_cast<std::uint32_t>(count), 0,
					strayed });
				mesh.LodIndices.insert(mesh.LodIndices.end(), before.begin(), before.end());
			}
		}
	}

	void BuildMeshLods(ModelMesh& mesh, const LodSettings& settings, JobSystem* workers, std::stop_token stop)
	{
		if (settings.Off)
		{
			mesh.Lods.clear();
			mesh.LodIndices.clear();
		}
		else if (mesh.Lods.empty())
			SimplifyMesh(mesh, workers, stop);
		else
			MeasureLods(mesh, settings, workers, stop);
		if (!mesh.Lods.empty() && !mesh.Indices.empty())
			ApplySizes(mesh, settings);
		for (const auto& lod : mesh.Lods)
			OrderTriangles(std::span(mesh.LodIndices).subspan(lod.FirstIndex, lod.IndexCount), mesh.Vertices.size());
		OrderTriangles(mesh.Indices, mesh.Vertices.size());
		OrderVertices(mesh);
	}
}
