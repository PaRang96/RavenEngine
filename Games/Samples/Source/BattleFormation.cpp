// The Battle scene's companies keep their shape (fixed step; docs/CrowdsDesign.md, section 19): when a unit falls, the
// men behind it in its file step up, so the front rank stays whole while the company has men; a file left much shorter
// than the others takes a man from the longest; and a reinforcement joins the back of the shortest file. Places a unit
// cannot walk to, on a rock, stay empty (section 22).

#include "SampleSystems.hpp"

#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Physics/PhysicsQueries.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <span>
#include <vector>

namespace Samples
{
	namespace
	{
		// The directions round a place in which the ground must be the company's too, as far as a unit's radius: the
		// four sides and the four corners between them.
		constexpr float Diagonal = 0.70710678f;
		constexpr std::array<std::array<float, 2>, 8> Round{ { { 1.0f, 0.0f }, { -1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.0f, -1.0f },
			{ Diagonal, Diagonal }, { Diagonal, -Diagonal }, { -Diagonal, Diagonal }, { -Diagonal, -Diagonal } } };
		// A file that meets this many closed places in a row has left the ground (the field's edge), not met a rock: its
		// other men stand on behind its last open place.
		constexpr std::size_t MostHoles = 16;
		// Ranks from the front whose ground chooses the company's patch: a fixed block, so its size does not change the
		// choice as men fall and join.
		constexpr std::size_t PatchRanks = 12;
	}

	Vec3 OpenGround::At(std::size_t place) const
	{
		auto unit = Shape;
		unit.Place = static_cast<std::uint16_t>(place);
		return Goal + PlaceInCompany(*Battle, unit);
	}

	bool OpenGround::IsOpen(std::size_t place) const
	{
		if (!Region)
			return true;
		// Clear of a rock's edge by a unit's radius, the one the Battle's movers have.
		const Vec3 at = At(place);
		const float radius = BattleMover(*Battle, Shape.Army).Radius;
		if (Physics->GetGroundRegion(at.X, at.Y) != Region)
			return false;
		return std::ranges::all_of(Round, [&](const std::array<float, 2>& way)
		{
			return Physics->GetGroundRegion(at.X + way[0] * radius, at.Y + way[1] * radius) == Region;
		});
	}

	OpenGround FindOpenGround(const PhysicsQueries& physics, const BattleComponent& battle, const BattleUnitComponent& shape,
		Vec3 goal)
	{
		OpenGround ground{ .Physics = &physics, .Battle = &battle, .Shape = shape, .Goal = goal };
		// The patch most places of the company's front ranks lie on; of two as common, the smaller number. It changes
		// only with the order, not as men fall, join or walk.
		static std::vector<std::uint32_t> regions;
		regions.clear();
		const std::size_t places = std::size_t{ std::max<std::uint16_t>(shape.Wide, 1) } * PatchRanks;
		for (std::size_t place = 0; place < places; ++place)
		{
			const Vec3 at = ground.At(place);
			if (const auto region = physics.GetGroundRegion(at.X, at.Y))
				regions.push_back(*region);
		}
		std::ranges::sort(regions);
		std::size_t most = 0;
		for (std::size_t first = 0, last = 0; first < regions.size(); first = last)
		{
			while (last < regions.size() && regions[last] == regions[first])
				++last;
			if (last - first > most)
			{
				most = last - first;
				ground.Region = regions[first];
			}
		}
		return ground;
	}

	std::size_t FillFile(const OpenGround& ground, std::uint16_t wide, std::size_t file, std::size_t count,
		std::vector<std::uint16_t>& places)
	{
		wide = std::max<std::uint16_t>(wide, 1);
		places.clear();
		std::size_t holes = 0, passed = 0, place = file;
		for (; places.size() < count && passed < MostHoles && place < BattleUnitComponent::NoPlace; place += wide)
			if (ground.IsOpen(place))
			{
				places.push_back(static_cast<std::uint16_t>(place));
				holes += passed;
				passed = 0;
			}
			else
				++passed;
		// The rest stand on behind the last open place, as if the ground were open.
		place = places.empty() ? file : places.back() + std::size_t{ wide };
		for (; places.size() < count; place += wide)
			places.push_back(static_cast<std::uint16_t>(std::min<std::size_t>(place, BattleUnitComponent::NoPlace - 1)));
		return holes;
	}

	namespace
	{
		struct Member
		{
			std::uint64_t Id = 0;
			ECS::Entity Entity;
			std::uint16_t Place = 0;
		};

		// Sorts a company's men into its files, front to back, and evens the files out: the men without a place join the
		// shortest, and a file two shorter than the longest takes a man from it.
		void BalanceFiles(std::span<const Member> members, std::size_t wide, std::vector<std::vector<Member>>& files)
		{
			static std::vector<Member> unplaced;
			files.resize(std::max(files.size(), wide));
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
		}

		// Each file's men take its open places front to back (FillFile), round where the company was sent; a man whose
		// place changes walks to it.
		void PlaceFiles(SystemContext& context, const BattleComponent& battle, const Member& first, std::size_t wide,
			std::span<const std::vector<Member>> files)
		{
			const auto& world = context.World;
			static std::vector<std::uint16_t> places;
			const auto* sent = world.TryGet<const ECS::MoverGoalComponent>(first.Entity);
			const auto ground = sent ? FindOpenGround(context.Physics, battle, *world.TryGet<const BattleUnitComponent>(first.Entity),
				sent->Goal) : OpenGround{};
			for (std::size_t file = 0; file < wide; ++file)
			{
				FillFile(ground, static_cast<std::uint16_t>(wide), file, files[file].size(), places);
				for (std::size_t rank = 0; rank < files[file].size(); ++rank)
				{
					const auto& member = files[file][rank];
					if (places[rank] == member.Place)
						continue;
					auto& unit = *world.TryGet<BattleUnitComponent>(member.Entity);
					unit.Place = places[rank];
					if (auto* goal = world.TryGet<ECS::MoverGoalComponent>(member.Entity))
					{
						goal->Offset = PlaceInCompany(battle, unit);
						goal->Arrived = false;
					}
				}
			}
		}
	}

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
		for (std::size_t company = 0; company < changed.size(); ++company)
		{
			auto& members = companies[company];
			if (!changed[company] || members.empty())
				continue;
			// In ID order, since a view's order is not the same on every run.
			std::ranges::sort(members, {}, &Member::Id);
			const std::size_t wide = std::max<std::uint16_t>(world.TryGet<const BattleUnitComponent>(members.front().Entity)->Wide, 1);
			BalanceFiles(members, wide, files);
			PlaceFiles(context, *battle, members.front(), wide, files);
		}
	}
}
