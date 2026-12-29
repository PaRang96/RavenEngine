// The player in the Battle scene (docs/CrowdsDesign.md, CR8 and section 19). Left-click a unit to select its company, or
// drag a box with the left button to select every company of one army inside it; selected units get an outline. With the
// right button, drag along the ground where the front should stand: the selected companies spread side by side along it,
// as wide as the drag, facing away from the camera. A right-click on the ground sends them there in the shape they
// have, turned toward where they go; a right-click on an enemy sends them after it, and they chase from then on, where
// otherwise they hold their ground. The left button only selects: a left-click on the ground clears the selection, so a
// click that misses a unit never moves an army (owner, 2026-12-29). Orders reach the fight as records of the input stream
// (FD-47), one for each company.

#include "SampleSystems.hpp"

#include "Raven/Components/OutlineComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Scene/SceneCommands.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <vector>

namespace Samples
{
	namespace
	{
		// Pixels a press and its release may be apart and still make a click.
		constexpr double ClickPixels = 6.0;
		// Companies one selection can hold: a bit each.
		constexpr std::uint16_t MostCompanies = 64;

		// Where the press now held down started.
		struct Press
		{
			bool Down = false;
			MouseButton Button = MouseButton::Left;
			double X = 0.0, Y = 0.0;
			Vec3 Point{};
			ECS::Entity Entity;
		};

		struct Company
		{
			std::uint16_t Index = 0;
			std::uint32_t Units = 0;
			std::uint16_t Wide = 10;
			Vec3 Middle{};
		};

		Vec3 Flat(Vec3 value) { return { value.X, value.Y, 0.0f }; }

		float Length(Vec3 value) { return std::sqrt(value.X * value.X + value.Y * value.Y); }

		// The selected companies that have units standing, with where they stand.
		std::vector<Company> Selected(const SceneAccess& world, const BattleSelectionComponent& selection)
		{
			std::vector<Company> companies(MostCompanies);
			world.View<const BattleUnitComponent, const ECS::TransformComponent>().Each(
				[&](ECS::Entity, const BattleUnitComponent& unit, const ECS::TransformComponent& transform)
				{
					if (unit.Army != selection.Army || unit.Company >= MostCompanies || unit.State == BattleState::Fallen ||
						!(selection.Companies >> unit.Company & 1u))
						return;
					auto& company = companies[unit.Company];
					company.Index = unit.Company;
					++company.Units;
					company.Wide = unit.Wide;
					company.Middle = company.Middle + Flat(transform.Position);
				});
			std::erase_if(companies, [](const Company& company) { return company.Units == 0; });
			for (auto& company : companies)
				company.Middle = company.Middle * (1.0f / static_cast<float>(company.Units));
			return companies;
		}

		void Send(SystemContext& context, const BattleSelectionComponent& selection, const Company& company, Vec3 goal,
			std::uint16_t wide, Vec3 facing, BattleStance stance)
		{
			BattleOrderComponent order;
			order.Army = selection.Army;
			order.Company = company.Index;
			order.Goal = goal;
			order.Wide = std::clamp<std::uint16_t>(wide, 1, static_cast<std::uint16_t>(std::max<std::uint32_t>(company.Units, 1)));
			order.FacingX = facing.X;
			order.FacingY = facing.Y;
			order.Stance = stance;
			context.Stream.Emit(order);
		}

		// The companies go to `point` in the shape they have, side by side across the way they go, facing it.
		void SendTo(SystemContext& context, const BattleComponent& battle, const BattleSelectionComponent& selection,
			Vec3 point, BattleStance stance)
		{
			auto companies = Selected(context.World, selection);
			if (companies.empty())
				return;
			Vec3 middle{};
			for (const auto& company : companies)
				middle = middle + company.Middle * (1.0f / static_cast<float>(companies.size()));
			Vec3 facing = Flat(point) - middle;
			if (Length(facing) < 0.1f)
				facing = { selection.Army == 0 ? 1.0f : -1.0f, 0.0f, 0.0f };
			facing = facing * (1.0f / Length(facing));
			const Vec3 left{ -facing.Y, facing.X, 0.0f };
			// Left to right as they stand, so no two cross on the way.
			std::ranges::sort(companies, [&](const Company& a, const Company& b)
			{
				const float x = Dot(a.Middle, left), y = Dot(b.Middle, left);
				return x != y ? x > y : a.Index < b.Index;
			});
			float width = 0.0f;
			for (const auto& company : companies)
				width += static_cast<float>(company.Wide) * battle.Spacing;
			float at = 0.5f * width;
			for (const auto& company : companies)
			{
				const float own = static_cast<float>(company.Wide) * battle.Spacing;
				Send(context, selection, company, Flat(point) + left * (at - 0.5f * own), company.Wide, facing, stance);
				at -= own;
			}
			Log(LogLevel::Info, std::format("{} {} going to ({:.0f}, {:.0f}){}", companies.size(),
				companies.size() == 1 ? "company" : "companies", point.X, point.Y,
				stance == BattleStance::Chase ? " to chase the enemy" : ""));
		}

		// The companies stand side by side along the front from `start` to `end`, sharing its width by their size, facing
		// away from the camera.
		void SendAlong(SystemContext& context, const BattleComponent& battle, const BattleSelectionComponent& selection,
			Vec3 start, Vec3 end)
		{
			auto companies = Selected(context.World, selection);
			const auto view = context.Services.GetPresentedView();
			const Vec3 along = Flat(end) - Flat(start);
			const float width = Length(along);
			if (companies.empty() || width < 0.1f)
				return;
			Vec3 left = along * (1.0f / width);
			Vec3 facing{ left.Y, -left.X, 0.0f };
			// The camera looks along the third row of its view matrix, negated.
			if (view && -(view->Camera.View(2, 0) * facing.X + view->Camera.View(2, 1) * facing.Y) < 0.0f)
			{
				facing = facing * -1.0f;
				left = left * -1.0f;
			}
			std::ranges::sort(companies, [&](const Company& a, const Company& b)
			{
				const float x = Dot(a.Middle, left), y = Dot(b.Middle, left);
				return x != y ? x > y : a.Index < b.Index;
			});
			std::uint32_t units = 0;
			for (const auto& company : companies)
				units += company.Units;
			const Vec3 middle = (Flat(start) + Flat(end)) * 0.5f;
			float at = 0.5f * width;
			for (const auto& company : companies)
			{
				const float own = width * static_cast<float>(company.Units) / static_cast<float>(units);
				const auto wide = static_cast<std::uint16_t>(std::max(1.0f, std::round(own / battle.Spacing)));
				Send(context, selection, company, middle + left * (at - 0.5f * own), wide, facing, BattleStance::Guard);
				at -= own;
			}
			Log(LogLevel::Info, std::format("{} {} forming a front {:.0f} m wide", companies.size(),
				companies.size() == 1 ? "company" : "companies", width));
		}

		// Every company of one army with a unit inside the box between two pixels of the view; the army with more units
		// inside it.
		void SelectInBox(SystemContext& context, BattleSelectionComponent& selection, const Press& press, const PickHit& release)
		{
			const auto view = context.Services.GetPresentedView();
			if (!view)
				return;
			const double left = std::min(press.X, release.ViewX), right = std::max(press.X, release.ViewX);
			const double top = std::min(press.Y, release.ViewY), bottom = std::max(press.Y, release.ViewY);
			std::array<std::uint64_t, 2> companies{};
			std::array<std::uint32_t, 2> inside{};
			context.World.View<const BattleUnitComponent, const ECS::TransformComponent>().Each(
				[&](ECS::Entity, const BattleUnitComponent& unit, const ECS::TransformComponent& transform)
				{
					if (unit.State == BattleState::Fallen || unit.Army > 1 || unit.Company >= MostCompanies)
						return;
					// Its chest, which the eye goes to.
					const auto pixel = WorldPointToScreen(view->Camera, view->Width, view->Height,
						transform.Position + Vec3{ 0.0f, 0.0f, 1.2f });
					if (!pixel || pixel->X < left || pixel->X > right || pixel->Y < top || pixel->Y > bottom)
						return;
					companies[unit.Army] |= std::uint64_t{ 1 } << unit.Company;
					++inside[unit.Army];
				});
			const std::uint8_t army = inside[1] > inside[0] ? 1 : 0;
			selection.Any = inside[army] != 0;
			selection.Army = army;
			selection.Companies = companies[army];
			if (selection.Any)
				Log(LogLevel::Info, std::format("Selected {} companies of the {} army", std::popcount(selection.Companies),
					army == 0 ? "west" : "east"));
		}
	}

	void BattleCommandSystem(SystemContext& context)
	{
		const auto& world = context.World;
		auto* selection = world.Single<BattleSelectionComponent>();
		const auto* battle = world.Single<const BattleComponent>();
		if (!selection || !battle)
			return;
		// View state between frames; a module reload forgets a press in progress, which is harmless.
		static Press press;
		for (const auto& pick : context.Picks)
		{
			if (!pick.Released)
			{
				press = { true, pick.Button, pick.ViewX, pick.ViewY, pick.Point, pick.Entity };
				continue;
			}
			if (!press.Down || press.Button != pick.Button)
				continue;
			press.Down = false;
			const bool click = std::hypot(pick.ViewX - press.X, pick.ViewY - press.Y) <= ClickPixels;
			const auto* unit = world.TryGet<const BattleUnitComponent>(press.Entity);
			if (pick.Button == MouseButton::Left)
			{
				if (!click)
					SelectInBox(context, *selection, press, pick);
				else if (unit && unit->Company < MostCompanies)
				{
					selection->Any = true;
					selection->Army = unit->Army;
					selection->Companies = std::uint64_t{ 1 } << unit->Company;
					Log(LogLevel::Info, std::format("Selected company {} of the {} army; right-drag to form a front, "
						"right-click the ground or an enemy to send it", unit->Company + 1, unit->Army == 0 ? "west" : "east"));
				}
				else if (selection->Any)
				{
					*selection = {};
					Log(LogLevel::Info, "Selection cleared");
				}
				continue;
			}
			if (!selection->Any)
				continue;
			if (!click)
				SendAlong(context, *battle, *selection, press.Point, pick.Point);
			else if (unit && unit->Army != selection->Army)
			{
				const auto* enemy = world.TryGet<const ECS::TransformComponent>(press.Entity);
				SendTo(context, *battle, *selection, enemy ? enemy->Position : press.Point, BattleStance::Chase);
			}
			else
				SendTo(context, *battle, *selection, press.Point, BattleStance::Guard);
		}
	}

	// Outlines follow the selection: also for units that join a company later.
	void BattleSelectionSystem(SystemContext& context)
	{
		const auto& world = context.World;
		const auto* selection = world.Single<const BattleSelectionComponent>();
		// Without a selection or an outline there is nothing to add or take away.
		if (!selection || (!selection->Any && world.Count<ECS::OutlineComponent>() == 0))
			return;
		world.View<const ECS::ParentComponent, const ECS::StaticMeshComponent>().Each(
			[&](ECS::Entity entity, const ECS::ParentComponent& parent, const ECS::StaticMeshComponent&)
			{
				const auto* unit = world.TryGet<const BattleUnitComponent>(world.Resolve(parent.Parent));
				if (!unit)
					return;
				const bool selected = selection->Any && unit->Army == selection->Army && unit->Company < MostCompanies &&
					(selection->Companies >> unit->Company & 1u) && unit->State != BattleState::Fallen;
				const bool outlined = world.TryGet<const ECS::OutlineComponent>(entity) != nullptr;
				if (selected && !outlined)
					context.Commands.Add(world.GetRef(entity), ECS::OutlineComponent{});
				else if (!selected && outlined)
					context.Commands.Remove<ECS::OutlineComponent>(world.GetRef(entity));
			});
	}
}
