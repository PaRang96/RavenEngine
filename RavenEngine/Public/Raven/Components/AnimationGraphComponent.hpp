#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Raven
{
	// A name of an animation graph (.ravenanim) as game code writes it: "speed", "attack". It becomes a number when the
	// game compiles, so there is no lookup by text while playing.
	struct AnimationName
	{
		std::uint64_t Value = 0;

		constexpr AnimationName(std::string_view name) noexcept : Value(ECS::Detail::StableHash(name)) {}
		constexpr AnimationName(const char* name) noexcept : AnimationName(std::string_view(name)) {}
		explicit constexpr AnimationName(std::uint64_t value) noexcept : Value(value) {}

		friend constexpr bool operator==(AnimationName, AnimationName) noexcept = default;
	};

	inline constexpr std::size_t MaxGraphParameters = 16;
	inline constexpr std::size_t MaxGraphLayers = 4;
}

namespace Raven::ECS
{
	// Plays an animation graph on the entity's AnimatorComponent (docs/CharactersDesign.md): the graph's states choose
	// the clips and their blends, and game code sets its parameters with Set and Fire below. The engine steps it on every
	// fixed step, after the game's systems, so gameplay that reads it is deterministic. While it plays, it writes the
	// animator's clip, times and crossfade; the animator's Speed still sets how fast everything runs.
	struct AnimationGraphComponent : Component
	{
		AssetRef<AnimationGraphAsset> Graph;
		// The parameters by name, in the graph's order once it has stepped. A trigger's value is what is left of its wait.
		std::array<std::uint64_t, MaxGraphParameters> Names{};
		std::array<float, MaxGraphParameters> Values{};
		// The values blends use, which follow Values at the parameter's `smooth`.
		std::array<float, MaxGraphParameters> Shown{};
		// Each layer's state by name, 0 before the first step; how far round it is, 0 to 1; and the seconds since it began.
		std::array<std::uint64_t, MaxGraphLayers> States{};
		std::array<float, MaxGraphLayers> Phases{};
		std::array<float, MaxGraphLayers> Elapsed{};
		// The state each layer is fading out of, 0 for none, and how far the fade has gone of its length, in seconds.
		std::array<std::uint64_t, MaxGraphLayers> FadeStates{};
		std::array<float, MaxGraphLayers> FadePhases{};
		std::array<float, MaxGraphLayers> FadeElapsed{};
		std::array<float, MaxGraphLayers> FadeLengths{};

		RAVEN_COMPONENT(Raven::ECS::AnimationGraphComponent, Graph, Names, Values, Shown, States, Phases, Elapsed, FadeStates,
			FadePhases, FadeElapsed, FadeLengths);
	};

	// Sets a parameter; a flag is on for anything but 0. False when all 16 places are taken by other names. A name the
	// graph does not have is dropped at the next step, with one warning in the log.
	constexpr bool Set(AnimationGraphComponent& graph, AnimationName name, float value) noexcept
	{
		for (std::size_t index = 0; index < MaxGraphParameters; ++index)
			if (graph.Names[index] == name.Value || graph.Names[index] == 0)
			{
				graph.Names[index] = name.Value;
				graph.Values[index] = value;
				return true;
			}
		return false;
	}

	constexpr bool Set(AnimationGraphComponent& graph, AnimationName name, bool on) noexcept
	{
		return Set(graph, name, on ? 1.0f : 0.0f);
	}

	// Fires a trigger: the next step's transitions see it, the first one that uses it takes it, and otherwise it passes
	// after its `wait`.
	constexpr bool Fire(AnimationGraphComponent& graph, AnimationName trigger) noexcept
	{
		return Set(graph, trigger, 1.0f);
	}

	// Whether `layer` (0 for the first) is in a state, from the moment it begins to fade in.
	constexpr bool InState(const AnimationGraphComponent& graph, AnimationName state, std::size_t layer = 0) noexcept
	{
		return layer < MaxGraphLayers && graph.States[layer] == state.Value;
	}
}
