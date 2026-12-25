// The crowd backend's gate (docs/CrowdsDesign.md, CR5 and CR6): one 60 Hz step of 5,000 and of 10,000 units, components
// read and written as in a game. Two armies march through each other around obstacles, then search for enemies. Run on
// the minimum-spec laptop and record the output in the design note:
//   out\build\x64-release\RavenEngine\CrowdBenchmark.exe [seconds per case]
// Fails when the workers and one thread, or two runs, end differently.

#include "Core/JobSystem.hpp"
#include "Physics/PhysicsWorld.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneProject.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>
#include <vector>

namespace
{
	using namespace Raven;
	using Clock = std::chrono::steady_clock;

	constexpr double Step = 1.0 / 60.0;

	double Milliseconds(Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); }

	struct Times
	{
		std::vector<double> Values;
		double At(double share)
		{
			std::sort(Values.begin(), Values.end());
			return Values.empty() ? 0.0 : Values[static_cast<std::size_t>(static_cast<double>(Values.size() - 1) * share)];
		}
	};

	struct Outcome
	{
		std::uint64_t Hash = 1469598103934665603ull;
		std::uint32_t Arrived = 0;
		std::uint32_t Close = 0;
		std::uint32_t Off = 0;
		double Travelled = 0.0;
		Times Crowd, Searches, Whole;
		double First = 0.0;
	};

	// `paced`: a step each 16.7 ms, as a game runs them, so workers that slept in between are part of the time.
	Outcome Run(std::uint32_t count, bool walls, int steps, std::uint32_t workers, bool paced)
	{
		JobSystem jobs(workers);
		ECS::Registry registry;
		Scene scene(registry);
		// The same persistent IDs on every run.
		scene.UseSimulationIds(true);
		scene.SeedIds(20251225);
		PhysicsWorld world(PhysicsLimits{}, &jobs);
		const auto box = [&](Vec3 position, Vec3 half)
		{
			const auto entity = scene.CreateEntity();
			ECS::TransformComponent transform;
			transform.Position = position;
			registry.Add(entity, transform);
			ECS::ColliderComponent collider;
			collider.Size = half;
			registry.Add(entity, collider);
		};
		box({ 0.0f, 0.0f, -0.5f }, { 120.0f, 100.0f, 0.5f });
		if (walls)
		{
			// Pillars where the armies start, and between them a wall with two gaps.
			for (int pillar = 0; pillar < 24; ++pillar)
				box({ (static_cast<float>(pillar % 6) - 2.5f) * 24.0f, (static_cast<float>(pillar / 6) - 1.5f) * 30.0f, 1.5f },
					{ 1.5f, 1.5f, 1.5f });
			for (const float y : { -62.0f, 0.0f, 62.0f })
				box({ 0.0f, y, 1.5f }, { 1.0f, 24.0f, 1.5f });
		}
		std::vector<ECS::Entity> units;
		const auto army = count / 2, files = static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<float>(army))));
		for (std::uint32_t index = 0; index < 2 * army; ++index)
		{
			const bool west = index < army;
			const float side = west ? -1.0f : 1.0f;
			const auto rank = index % army / files, file = index % army % files;
			const float x = side * (20.0f + static_cast<float>(rank) * 1.2f);
			const float y = (static_cast<float>(file) - 0.5f * static_cast<float>(files - 1)) * 1.2f;
			const auto entity = scene.CreateEntity();
			ECS::TransformComponent transform;
			transform.Position = { x, y, 0.0f };
			registry.Add(entity, transform);
			ECS::MoverComponent mover;
			mover.Backend = ECS::MoverBackend::Crowd;
			mover.Origin = ECS::MoverOrigin::Feet;
			mover.MaxSpeed = 3.0f;
			mover.Layer = west ? 1 : 2;
			registry.Add(entity, mover);
			ECS::MoverGoalComponent goal;
			goal.Goal = { -side * 50.0f, 0.0f, 0.0f };
			goal.Offset = { x - side * 50.0f, y, 0.0f };
			registry.Add(entity, goal);
			units.push_back(entity);
		}
		Outcome outcome;
		std::vector<UnitSearch> searches;
		auto next = Clock::now();
		for (int step = 0; step < steps; ++step)
		{
			world.ReleaseQueryResults();
			// An eighth of the units look for an enemy each step, as combat rules would.
			auto start = Clock::now();
			searches.clear();
			for (std::size_t unit = static_cast<std::size_t>(step % 8); unit < units.size(); unit += 8)
			{
				const auto* transform = registry.TryGet<const ECS::TransformComponent>(units[unit]);
				searches.push_back({ transform->Position, 12.0f, unit < army ? 4u : 2u, units[unit] });
			}
			for (const auto& hit : world.FindNearestUnits(searches))
				outcome.Hash = (outcome.Hash ^ std::bit_cast<std::uint32_t>(hit.Distance)) * 1099511628211ull;
			const double searched = Milliseconds(Clock::now() - start);
			start = Clock::now();
			world.Step(scene, registry, Step);
			const double whole = Milliseconds(Clock::now() - start);
			if (step == 0)
				outcome.First = whole;
			else
			{
				outcome.Searches.Values.push_back(searched);
				outcome.Whole.Values.push_back(whole);
				outcome.Crowd.Values.push_back(static_cast<double>(world.GetStats().CrowdNanoseconds) * 1.0e-6);
			}
			if (paced)
			{
				next = std::max(next + std::chrono::microseconds(16667), Clock::now());
				std::this_thread::sleep_until(next);
			}
		}
		std::vector<Vec3> places;
		for (const auto unit : units)
		{
			const auto position = registry.TryGet<const ECS::TransformComponent>(unit)->Position;
			for (const float value : { position.X, position.Y, position.Z })
				outcome.Hash = (outcome.Hash ^ std::bit_cast<std::uint32_t>(value)) * 1099511628211ull;
			outcome.Arrived += registry.TryGet<const ECS::MoverGoalComponent>(unit)->Arrived ? 1u : 0u;
			outcome.Off += std::abs(position.Z) > 0.01f ? 1u : 0u;
			places.push_back(position);
		}
		for (std::size_t first = 0; first < places.size(); ++first)
			for (std::size_t second = first + 1; second < places.size(); ++second)
			{
				const float dx = places[first].X - places[second].X, dy = places[first].Y - places[second].Y;
				outcome.Close += dx * dx + dy * dy < 0.6f * 0.6f ? 1u : 0u;
			}
		return outcome;
	}
}

int main(int argc, char** argv)
{
	try
	{
		const int steps = std::max(2, (argc > 1 ? std::atoi(argv[1]) : 8) * 60);
		const auto workers = JobSystem::DefaultWorkerCount();
		std::printf("%u workers, %d steps, ms a step: typical / slow 5%%\n", workers, steps);
		bool same = true;
		for (const std::uint32_t count : { 5000u, 10000u })
			for (const bool walls : { false, true })
			{
				auto run = Run(count, walls, steps, workers, true);
				const auto again = Run(count, walls, steps, 1, false);
				same = same && run.Hash == again.Hash;
				std::printf("%u units, %s: movement %.2f / %.2f, searches %.2f / %.2f, whole physics step %.2f / %.2f, first step %.1f; "
					"%u arrived, %u pairs overlap deeply, %u off the ground; one thread %.2f; same result: %s\n", count,
					walls ? "around walls" : "open ground", run.Crowd.At(0.5), run.Crowd.At(0.95), run.Searches.At(0.5), run.Searches.At(0.95),
					run.Whole.At(0.5), run.Whole.At(0.95), run.First, run.Arrived, run.Close, run.Off,
					Times(again.Crowd).At(0.5), same ? "yes" : "NO");
				std::fflush(stdout);
			}
		// The armies' whole way, unpaced: about 100 m at 3 m/s with the crush in the gaps.
		const auto march = Run(5000, true, 90 * 60, workers, false);
		std::printf("5000 units after 90 s around walls: %u arrived, %u pairs overlap deeply, %u off the ground\n", march.Arrived,
			march.Close, march.Off);
		return same ? 0 : 1;
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "%s\n", error.what());
		return 1;
	}
}
