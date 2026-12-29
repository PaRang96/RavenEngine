// The Battle scene's companies keep their shape (fixed step; docs/CrowdsDesign.md, section 19): when a unit falls, the
// men behind it in its file step up, so the front rank stays whole while the company has men; a file left much shorter
// than the others takes a man from the longest; and a reinforcement joins the back of the shortest file.

#include "SampleSystems.hpp"

#include "Raven/Components/PhysicsComponents.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace Samples
{
	void BattleFormationSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* battle = world.Single<const BattleComponent>();
		if (!battle)
			return;
		// Companies to reshape: one lost a unit this step, or has one without a place.
		static std::vector<std::uint8_t> changed;
		changed.clear();
		const auto key = [](const BattleUnitComponent& unit) { return std::size_t{ unit.Company } * 2 + unit.Army; };
		world.View<const BattleUnitComponent>().Each([&](ECS::Entity, const BattleUnitComponent& unit)
		{
			const bool fell = unit.State == BattleState::Fallen && unit.Timer == 0.0f;
			if (!fell && !(unit.State != BattleState::Fallen && unit.Place == BattleUnitComponent::NoPlace))
				return;
			if (key(unit) >= changed.size())
				changed.resize(key(unit) + 1, 0);
			changed[key(unit)] = 1;
		});
		if (changed.empty())
			return;
		struct Member
		{
			std::uint64_t Id = 0;
			ECS::Entity Entity;
			std::uint16_t Place = 0;
		};
		static std::vector<std::vector<Member>> companies;
		companies.resize(std::max(companies.size(), changed.size()));
		for (auto& members : companies)
			members.clear();
		world.View<const BattleUnitComponent>().Each([&](ECS::Entity entity, const BattleUnitComponent& unit)
		{
			if (unit.State != BattleState::Fallen && key(unit) < changed.size() && changed[key(unit)])
				companies[key(unit)].push_back({ world.GetRef(entity).Id, entity, unit.Place });
		});
		static std::vector<std::vector<Member>> files;
		static std::vector<Member> unplaced;
		for (std::size_t company = 0; company < changed.size(); ++company)
		{
			auto& members = companies[company];
			if (!changed[company] || members.empty())
				continue;
			// In ID order, since a view's order is not the same on every run.
			std::ranges::sort(members, {}, &Member::Id);
			const auto wide = std::max<std::uint16_t>(world.TryGet<const BattleUnitComponent>(members.front().Entity)->Wide, 1);
			files.resize(std::max<std::size_t>(files.size(), wide));
			for (std::size_t file = 0; file < wide; ++file)
				files[file].clear();
			unplaced.clear();
			for (const auto& member : members)
				if (member.Place == BattleUnitComponent::NoPlace)
					unplaced.push_back(member);
				else
					files[member.Place % wide].push_back(member);
			// Front to back in each file: who stood farther forward stays so.
			for (std::size_t file = 0; file < wide; ++file)
				std::ranges::sort(files[file], [](const Member& left, const Member& right)
				{
					return left.Place != right.Place ? left.Place < right.Place : left.Id < right.Id;
				});
			// The shortest file, the middle one first among equals; and the longest, the outer one first.
			const float middle = 0.5f * static_cast<float>(wide - 1);
			const auto shortest = [&]
			{
				std::size_t best = 0;
				for (std::size_t file = 1; file < wide; ++file)
					if (files[file].size() < files[best].size() || (files[file].size() == files[best].size() &&
						std::abs(static_cast<float>(file) - middle) < std::abs(static_cast<float>(best) - middle)))
						best = file;
				return best;
			};
			const auto longest = [&]
			{
				std::size_t best = 0;
				for (std::size_t file = 1; file < wide; ++file)
					if (files[file].size() > files[best].size() || (files[file].size() == files[best].size() &&
						std::abs(static_cast<float>(file) - middle) > std::abs(static_cast<float>(best) - middle)))
						best = file;
				return best;
			};
			for (const auto& member : unplaced)
				files[shortest()].push_back(member);
			for (;;)
			{
				const auto from = longest(), to = shortest();
				if (files[from].size() < files[to].size() + 2)
					break;
				files[to].push_back(files[from].back());
				files[from].pop_back();
			}
			for (std::size_t file = 0; file < wide; ++file)
				for (std::size_t rank = 0; rank < files[file].size(); ++rank)
				{
					const auto& member = files[file][rank];
					const auto place = static_cast<std::uint16_t>(rank * wide + file);
					if (place == member.Place)
						continue;
					auto& unit = *world.TryGet<BattleUnitComponent>(member.Entity);
					unit.Place = place;
					if (auto* goal = world.TryGet<ECS::MoverGoalComponent>(member.Entity))
					{
						goal->Offset = PlaceInCompany(*battle, unit);
						goal->Arrived = false;
					}
				}
		}
	}
}
