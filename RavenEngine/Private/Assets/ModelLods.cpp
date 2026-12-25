#include "Assets/ModelLods.hpp"

#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <map>
#include <optional>
#include <utility>

namespace Raven
{
	namespace
	{
		struct LodName
		{
			std::string_view Base;
			std::uint32_t Lod = 0;
		};

		// "Body_LOD2" is LOD 2 of "Body", in capitals or not; nothing for a name without such an ending.
		std::optional<LodName> SplitLodName(std::string_view name) noexcept
		{
			std::size_t digits = 0;
			while (digits < name.size() && name[name.size() - 1 - digits] >= '0' && name[name.size() - 1 - digits] <= '9')
				++digits;
			constexpr std::string_view Mark = "_lod";
			// More digits than this are a catalogue number rather than a LOD's.
			constexpr std::size_t MaxDigits = 2;
			if (digits == 0 || digits > MaxDigits || name.size() < digits + Mark.size())
				return std::nullopt;
			const auto base = name.substr(0, name.size() - digits - Mark.size());
			for (std::size_t index = 0; index < Mark.size(); ++index)
			{
				const char character = name[base.size() + index];
				const char lower = character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
				if (lower != Mark[index])
					return std::nullopt;
			}
			std::uint32_t lod = 0;
			for (const char digit : name.substr(name.size() - digits))
				lod = lod * 10 + static_cast<std::uint32_t>(digit - '0');
			return LodName{ base, lod };
		}
	}

	std::vector<LodLink> LinkLods(std::span<const LodNode> nodes, std::vector<std::string>& problems)
	{
		std::vector<LodLink> links(nodes.size());
		std::vector<std::string> keys(nodes.size());
		// Nodes may share a name: the second of a name's LOD 1 belongs to the second full mesh of that name.
		std::map<std::pair<std::string, std::uint32_t>, std::uint32_t> seen;
		std::map<std::pair<std::string, std::uint32_t>, std::int32_t> full;
		std::vector<std::uint32_t> repeats(nodes.size());
		for (std::size_t index = 0; index < nodes.size(); ++index)
		{
			const auto& node = nodes[index];
			const auto parent = static_cast<std::size_t>(std::max(node.Parent, 0));
			const auto split = SplitLodName(node.Name);
			links[index].Lod = split ? split->Lod : node.Parent < 0 ? 0 : links[parent].Lod;
			keys[index] = (node.Parent < 0 ? std::string() : keys[parent]) + '/' + std::string(split ? split->Base : node.Name);
			if (!node.Mesh)
				continue;
			repeats[index] = seen[{ keys[index], links[index].Lod }]++;
			if (links[index].Lod == 0)
				full.emplace(std::pair{ keys[index], repeats[index] }, static_cast<std::int32_t>(index));
		}
		for (std::size_t index = 0; index < nodes.size(); ++index)
		{
			if (!nodes[index].Mesh || links[index].Lod == 0)
				continue;
			const auto named = "mesh \"" + std::string(nodes[index].Name) + "\"";
			if (links[index].Lod >= RAVEN_MESH_LODS)
			{
				problems.push_back(named + " is past LOD" + std::to_string(RAVEN_MESH_LODS - 1) + ", the last LOD Raven draws; it is "
					"an ordinary part");
				continue;
			}
			if (const auto found = full.find({ keys[index], repeats[index] }); found != full.end())
				links[index].Full = found->second;
			else
				problems.push_back(named + " has no full mesh of the same name; it is an ordinary part");
		}
		return links;
	}

	void SplitLods(ModelMesh& mesh, std::span<const std::uint32_t> indices, std::span<const std::size_t> starts)
	{
		const auto end = [&](std::size_t version) { return version + 1 < starts.size() ? starts[version + 1] : indices.size(); };
		const auto full = indices.first(end(0));
		mesh.Indices.assign(full.begin(), full.end());
		const auto simpler = indices.subspan(full.size());
		mesh.LodIndices.assign(simpler.begin(), simpler.end());
		for (std::size_t version = 1; version < starts.size(); ++version)
			mesh.Lods.push_back({ static_cast<std::uint32_t>(starts[version] - full.size()),
				static_cast<std::uint32_t>(end(version) - starts[version]), 0, 0.0f });
	}
}
