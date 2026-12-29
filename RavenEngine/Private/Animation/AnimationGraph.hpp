#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Core/Api.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	// An animation graph (docs/CharactersDesign.md; docs/AnimationGuide.md explains the format): which clips a character
	// plays, how they blend, and when it changes between them. Text, one setting per line, `#` starts a comment:
	//
	//   raven-animation-graph 1
	//   id 4c1e9a52-...
	//   parameter speed 0 smooth 0.15      a number, and the seconds blends take to follow it
	//   flag airborne                      on or off
	//   trigger attack wait 0.2            fired by the game; waits this long for a transition to use it
	//
	//   layer Body
	//   state Move                         the first state is where the layer starts
	//     blend speed                      one parameter, or two; every clip runs in step
	//       0.0 clip 0b47e26c-...
	//       1.4 clip 9c1d...
	//   state Fall
	//     clip 77aa... loop speed 1.2      loop or once; loop unless it says so
	//   state Dodge
	//     clip 55c1... once movement 2     the clip moves the character, here twice as far as it was made
	//       event step 0.31                tells the game, 0.31 seconds into the clip above
	//   transition Move -> Fall when airborne fade 0.15
	//   transition any -> Move when not airborne and speed > 0.1
	//
	//   layer Arms mask chest              plays over the layers before it, on `chest` and every joint below
	//     mask head weight 0.5             more joints; the last line that names a joint decides
	//   state Rest
	//     empty                            shows the layers below
	//   state Swing
	//     clip 12ef... once
	//   transition Rest -> Swing when attack fade 0.1
	//   transition Swing -> Rest at end fade 0.2
	//
	//   layer Breath additive weight 0.5   adds what its clips change from their first frame
	//
	// A mistake is an error that names its line, so a typo never silently plays something else.
	struct AnimationGraph
	{
		// The clips of one blend.
		static constexpr std::size_t MaxBlendClips = 8;
		static constexpr std::size_t MaxClipEvents = 8;

		enum class ParameterKind : std::uint8_t { Number, Flag, Trigger };

		struct Parameter
		{
			std::uint64_t Name = 0;
			std::string Text;
			ParameterKind Kind = ParameterKind::Number;
			float Default = 0.0f;
			// A number's `smooth`, a trigger's `wait`.
			float Seconds = 0.0f;
		};

		struct Event
		{
			std::uint64_t Name = 0;
			std::string Text;
			// Into the clip.
			float Seconds = 0.0f;
		};

		struct BlendClip
		{
			// In Clips.
			std::uint32_t Clip = 0;
			// Where it shows alone, along the state's parameters.
			float X = 0.0f;
			float Y = 0.0f;
			// Sent while this is the clip that shows most.
			std::vector<Event> Events;
		};

		struct State
		{
			std::uint64_t Name = 0;
			std::string Text;
			// None for an empty state, one for a single clip, up to MaxBlendClips for a blend.
			std::vector<BlendClip> Blend;
			// What a blend goes along, in Parameters.
			std::optional<std::uint32_t> AlongX;
			std::optional<std::uint32_t> AlongY;
			bool Loop = true;
			float Speed = 1.0f;
			// How many times as far as its clips the state moves the character; 0 leaves that to the game.
			float Movement = 0.0f;
		};

		struct Condition
		{
			enum class Test : std::uint8_t { On, Off, Above, Below };

			std::uint32_t Parameter = 0;
			Test Is = Test::On;
			float Value = 0.0f;
		};

		struct Transition
		{
			// Empty for `any`.
			std::optional<std::uint32_t> From;
			std::uint32_t To = 0;
			std::vector<Condition> When;
			bool AtEnd = false;
			float Fade = 0.0f;
		};

		struct Mask
		{
			// A joint's name, or the end of its name path; every joint below it too.
			std::string Joint;
			float Weight = 1.0f;
		};

		struct Layer
		{
			std::string Text;
			// Empty for every joint.
			std::vector<Mask> Masks;
			bool Additive = false;
			float Weight = 1.0f;
			std::vector<State> States;
			// The first that may go wins.
			std::vector<Transition> Transitions;
		};

		AssetId Id;
		std::vector<Parameter> Parameters;
		std::vector<Layer> Layers;
		// Every clip once.
		std::vector<AssetId> Clips;
		// The most events one step of one character sends, and whether any state moves it.
		std::uint32_t MostEvents = 0;
		bool Moves = false;
	};

	// Throws std::runtime_error, naming the line. Exported for the content tools, which stage a graph's clips with it.
	RAVEN_API AnimationGraph ParseAnimationGraph(std::span<const std::byte> bytes, const std::filesystem::path& path);
}
