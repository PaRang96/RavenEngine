#include "Animation/AnimationGraph.hpp"

#include "Assets/ModelFile.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iomanip>
#include <iterator>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace Raven
{
	namespace
	{
		using Graph = AnimationGraph;

		// More than a person writes for one layer; a longer list is a mistake or a generated file gone wrong.
		constexpr std::size_t MaxStates = 64;
		constexpr float MaxSeconds = 60.0f;

		// The format's own words, which no parameter or state may be called.
		constexpr std::array ReservedWords{ "any", "when", "and", "not", "at", "end", "fade", "clip", "blend", "empty", "loop",
			"once", "movement", "event", "->" };

		class Words
		{
		public:
			explicit Words(const std::string& line) : m_Input(line)
			{
				m_Input.imbue(std::locale::classic());
			}

			// The next word, or a quoted text; empty at the end of the line.
			std::string Next()
			{
				std::string word;
				if (!(m_Input >> std::quoted(word)))
					return {};
				return word;
			}

			std::string Peek()
			{
				const auto place = m_Input.tellg();
				auto word = Next();
				m_Input.clear();
				m_Input.seekg(place);
				return word;
			}

			// Takes the next word if it is `word`.
			bool Take(std::string_view word)
			{
				if (Peek() != word)
					return false;
				Next();
				return true;
			}

			void Expect(std::string_view word)
			{
				if (!Take(word))
					throw std::runtime_error(std::format("expected '{}'", word));
			}

			float Number(float low, float high, std::string_view what)
			{
				float value = 0.0f;
				if (!(m_Input >> value) || !std::isfinite(value) || value < low || value > high)
					throw std::runtime_error(std::format("expected {}, {:g} to {:g}", what, low, high));
				return value;
			}

			// A number if one is next.
			std::optional<float> TryNumber()
			{
				const auto place = m_Input.tellg();
				float value = 0.0f;
				if (m_Input >> value && std::isfinite(value))
					return value;
				m_Input.clear();
				m_Input.seekg(place);
				return std::nullopt;
			}

			std::string Name(std::string_view what)
			{
				auto name = Next();
				if (name.empty())
					throw std::runtime_error(std::format("expected {}", what));
				if (std::ranges::find(ReservedWords, name) != ReservedWords.end())
					throw std::runtime_error(std::format("'{}' is a word of the format and cannot be {}", name, what));
				return name;
			}

			void End()
			{
				if (const auto extra = Next(); !extra.empty())
					throw std::runtime_error(std::format("unexpected '{}'", extra));
			}

		private:
			std::istringstream m_Input;
		};

		// A transition's names, looked up once its layer's states are all known.
		struct NamedTransition
		{
			Graph::Transition Transition;
			std::string From;
			std::string To;
			std::size_t Line = 0;
		};

		template<typename T>
		std::uint64_t NewName(const std::vector<T>& existing, const std::string& text, std::string_view what)
		{
			const auto name = AnimationName(text).Value;
			for (const auto& other : existing)
				if (other.Name == name)
					throw std::runtime_error(other.Text == text ? std::format("a second {} \"{}\"", what, text) :
						std::format("\"{}\" and \"{}\" cannot be told apart; rename one", text, other.Text));
			return name;
		}

		class Parser
		{
		public:
			Graph Parse(std::span<const std::byte> bytes, const std::string& file)
			{
				std::istringstream input(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
				std::string line;
				const auto located = [&](const std::exception& error)
				{
					return std::runtime_error(std::format("{} line {}: {}", file, m_Line, error.what()));
				};
				while (std::getline(input, line))
				{
					++m_Line;
					if (const auto comment = line.find('#'); comment != std::string::npos)
						line.erase(comment);
					try
					{
						if (Words words(line); Read(words))
							words.End();
					}
					catch (const std::exception& error)
					{
						throw located(error);
					}
				}
				try
				{
					FinishLayer();
					if (!m_Header)
						throw std::runtime_error("expected raven-animation-graph 1");
					if (m_Graph.Layers.empty())
						throw std::runtime_error("a graph needs at least one layer");
				}
				catch (const std::exception& error)
				{
					throw located(error);
				}
				return std::move(m_Graph);
			}

		private:
			// False for an empty line.
			bool Read(Words& words)
			{
				if (m_InBlend)
					if (const auto x = words.TryNumber())
					{
						ReadBlendClip(words, *x);
						return true;
					}
				const auto key = words.Next();
				if (key.empty())
					return false;
				if (!m_Header)
				{
					if (key != "raven-animation-graph" || words.Next() != "1")
						throw std::runtime_error("expected raven-animation-graph 1");
					m_Header = true;
				}
				else if (key == "id")
					m_Graph.Id = AssetId::Parse(words.Next());
				else if (key == "parameter" || key == "flag" || key == "trigger")
					ReadParameter(words, key);
				else if (key == "layer")
					ReadLayer(words);
				else if (key == "mask")
					ReadMask(words, OpenLayer());
				else if (key == "state")
					ReadState(words);
				else if (key == "clip" || key == "blend" || key == "empty")
					ReadMotion(words, key);
				else if (key == "event")
					ReadEvent(words);
				else if (key == "transition")
					ReadTransition(words);
				else
					throw std::runtime_error(std::format("unknown setting '{}'", key));
				return true;
			}

			Graph::Layer& OpenLayer()
			{
				if (m_Graph.Layers.empty())
					throw std::runtime_error("this line belongs inside a layer");
				return m_Graph.Layers.back();
			}

			std::uint32_t FindParameter(const std::string& name) const
			{
				const auto found = std::ranges::find(m_Graph.Parameters, name, &Graph::Parameter::Text);
				if (found == m_Graph.Parameters.end())
					throw std::runtime_error(std::format("no parameter is called \"{}\"", name));
				return static_cast<std::uint32_t>(found - m_Graph.Parameters.begin());
			}

			std::uint32_t FindClip(const std::string& text)
			{
				const auto id = AssetId::Parse(text);
				const auto found = std::ranges::find(m_Graph.Clips, id);
				if (found != m_Graph.Clips.end())
					return static_cast<std::uint32_t>(found - m_Graph.Clips.begin());
				m_Graph.Clips.push_back(id);
				return static_cast<std::uint32_t>(m_Graph.Clips.size() - 1);
			}

			void ReadParameter(Words& words, const std::string& kind)
			{
				if (!m_Graph.Layers.empty())
					throw std::runtime_error("parameters come before the first layer");
				if (m_Graph.Parameters.size() == MaxGraphParameters)
					throw std::runtime_error(std::format("a graph has at most {} parameters", MaxGraphParameters));
				Graph::Parameter parameter;
				parameter.Text = words.Name("a parameter's name");
				parameter.Name = NewName(m_Graph.Parameters, parameter.Text, "parameter");
				if (kind == "parameter")
				{
					parameter.Default = words.TryNumber().value_or(0.0f);
					if (words.Take("smooth"))
						parameter.Seconds = words.Number(0.0f, MaxSeconds, "seconds");
				}
				else if (kind == "flag")
				{
					parameter.Kind = Graph::ParameterKind::Flag;
					parameter.Default = words.Take("on") ? 1.0f : 0.0f;
				}
				else
				{
					parameter.Kind = Graph::ParameterKind::Trigger;
					if (words.Take("wait"))
						parameter.Seconds = words.Number(0.0f, MaxSeconds, "seconds");
				}
				m_Graph.Parameters.push_back(std::move(parameter));
			}

			void ReadLayer(Words& words)
			{
				FinishLayer();
				if (m_Graph.Layers.size() == MaxGraphLayers)
					throw std::runtime_error(std::format("a graph has at most {} layers", MaxGraphLayers));
				Graph::Layer layer;
				layer.Text = words.Name("a layer's name");
				if (std::ranges::find(m_Graph.Layers, layer.Text, &Graph::Layer::Text) != m_Graph.Layers.end())
					throw std::runtime_error(std::format("a second layer \"{}\"", layer.Text));
				layer.Additive = words.Take("additive");
				if (words.Take("weight"))
					layer.Weight = words.Number(0.0f, 1.0f, "a weight");
				if (words.Take("mask"))
					ReadMask(words, layer);
				if (m_Graph.Layers.empty() && (layer.Additive || layer.Weight != 1.0f || !layer.Masks.empty()))
					throw std::runtime_error("the first layer moves the whole body: it has no mask, weight or additive");
				m_Graph.Layers.push_back(std::move(layer));
				m_LayerLine = m_Line;
			}

			void ReadMask(Words& words, Graph::Layer& layer)
			{
				if (m_Graph.Layers.size() == 1 && &layer == &m_Graph.Layers.front())
					throw std::runtime_error("the first layer moves the whole body: it has no mask");
				Graph::Mask mask;
				mask.Joint = words.Next();
				if (mask.Joint.empty())
					throw std::runtime_error("expected a joint's name");
				if (words.Take("weight"))
					mask.Weight = words.Number(0.0f, 1.0f, "a weight");
				layer.Masks.push_back(std::move(mask));
			}

			void ReadState(Words& words)
			{
				FinishState();
				auto& layer = OpenLayer();
				if (layer.States.size() == MaxStates)
					throw std::runtime_error(std::format("a layer has at most {} states", MaxStates));
				Graph::State state;
				state.Text = words.Name("a state's name");
				state.Name = NewName(layer.States, state.Text, "state");
				layer.States.push_back(std::move(state));
				m_StateLine = m_Line;
				m_InState = true;
			}

			void ReadMotion(Words& words, const std::string& kind)
			{
				if (!m_InState)
					throw std::runtime_error("this line belongs inside a state");
				if (m_StateLine == 0)
					throw std::runtime_error("the state already says what it plays");
				m_StateLine = 0;
				auto& state = OpenLayer().States.back();
				if (kind == "empty")
				{
					if (m_Graph.Layers.size() == 1)
						throw std::runtime_error("the first layer has nothing below it to show, so its states need a clip");
					return;
				}
				if (kind == "clip")
					state.Blend.push_back({ FindClip(words.Next()) });
				else
				{
					state.AlongX = FindParameter(words.Name("a parameter to blend along"));
					if (const auto next = words.Peek(); !next.empty() && next != "loop" && next != "once" && next != "movement")
						state.AlongY = FindParameter(words.Next());
					m_InBlend = true;
				}
				if (words.Take("once"))
					state.Loop = false;
				else
					words.Take("loop");
				if (words.Take("speed"))
					state.Speed = words.Number(0.01f, 100.0f, "a speed");
				if (words.Take("movement"))
				{
					if (m_Graph.Layers.size() != 1)
						throw std::runtime_error("only the first layer moves the character");
					state.Movement = words.Peek().empty() ? 1.0f : words.Number(0.01f, 100.0f, "how many times as far");
					m_Graph.Moves = true;
				}
			}

			void ReadEvent(Words& words)
			{
				if (!m_InState || OpenLayer().States.back().Blend.empty())
					throw std::runtime_error("an event belongs to the clip on the line above it");
				auto& events = OpenLayer().States.back().Blend.back().Events;
				if (events.size() == Graph::MaxClipEvents)
					throw std::runtime_error(std::format("a clip has at most {} events", Graph::MaxClipEvents));
				Graph::Event event;
				event.Text = words.Name("an event's name");
				event.Name = AnimationName(event.Text).Value;
				event.Seconds = words.Number(0.0f, static_cast<float>(MaxAnimationSeconds), "seconds into the clip");
				events.push_back(std::move(event));
			}

			void ReadBlendClip(Words& words, float x)
			{
				auto& state = OpenLayer().States.back();
				if (state.Blend.size() == Graph::MaxBlendClips)
					throw std::runtime_error(std::format("a blend has at most {} clips", Graph::MaxBlendClips));
				Graph::BlendClip clip{ 0, x, state.AlongY ? words.Number(-1.0e6f, 1.0e6f, "the second parameter's value") : 0.0f };
				words.Expect("clip");
				clip.Clip = FindClip(words.Next());
				for (const auto& other : state.Blend)
					if (other.X == clip.X && other.Y == clip.Y)
						throw std::runtime_error("two clips at one place of the blend");
				state.Blend.push_back(clip);
			}

			void ReadTransition(Words& words)
			{
				FinishState();
				OpenLayer();
				NamedTransition named;
				named.Line = m_Line;
				named.From = words.Take("any") ? std::string() : words.Name("the state it leaves");
				words.Expect("->");
				named.To = words.Name("the state it goes to");
				if (words.Take("when"))
					do
						named.Transition.When.push_back(ReadCondition(words));
					while (words.Take("and"));
				if (words.Take("at"))
				{
					words.Expect("end");
					named.Transition.AtEnd = true;
				}
				if (named.Transition.When.empty() && !named.Transition.AtEnd)
					throw std::runtime_error("a transition needs 'when' or 'at end', or it would leave the state at once");
				if (words.Take("fade"))
					named.Transition.Fade = words.Number(0.0f, MaxSeconds, "seconds");
				m_Transitions.push_back(std::move(named));
			}

			Graph::Condition ReadCondition(Words& words)
			{
				using Test = Graph::Condition::Test;
				Graph::Condition condition;
				if (words.Take("not"))
					condition.Is = Test::Off;
				condition.Parameter = FindParameter(words.Name("a parameter"));
				const bool number = m_Graph.Parameters[condition.Parameter].Kind == Graph::ParameterKind::Number;
				if (number)
				{
					const auto test = words.Next();
					if (condition.Is == Test::Off || (test != ">" && test != "<"))
						throw std::runtime_error(std::format("\"{}\" is a number: compare it with > or <",
							m_Graph.Parameters[condition.Parameter].Text));
					condition.Is = test == ">" ? Test::Above : Test::Below;
					condition.Value = words.Number(-1.0e6f, 1.0e6f, "a value");
				}
				return condition;
			}

			// The state before this line says what it plays, and a blend has somewhere to blend to.
			void FinishState()
			{
				if (m_StateLine != 0)
					throw std::runtime_error(std::format("the state on line {} needs a clip, a blend or empty", m_StateLine));
				if (m_InBlend && OpenLayer().States.back().Blend.size() < 2)
					throw std::runtime_error(std::format("the blend of state \"{}\" needs at least two clips",
						OpenLayer().States.back().Text));
				m_InBlend = m_InState = false;
			}

			void FinishLayer()
			{
				FinishState();
				if (m_Graph.Layers.empty())
					return;
				auto& layer = m_Graph.Layers.back();
				if (layer.States.empty())
					throw std::runtime_error(std::format("layer \"{}\" (line {}) needs a state", layer.Text, m_LayerLine));
				const auto find = [&](const NamedTransition& named, const std::string& name)
				{
					const auto found = std::ranges::find(layer.States, name, &Graph::State::Text);
					if (found == layer.States.end())
						throw std::runtime_error(std::format("line {}: layer \"{}\" has no state \"{}\"", named.Line, layer.Text, name));
					return static_cast<std::uint32_t>(found - layer.States.begin());
				};
				for (auto& named : m_Transitions)
				{
					auto& transition = named.Transition;
					transition.To = find(named, named.To);
					if (!named.From.empty())
						transition.From = find(named, named.From);
					if (transition.From == transition.To)
						throw std::runtime_error(std::format("line {}: a state cannot go to itself", named.Line));
					if (transition.AtEnd && (!transition.From || layer.States[*transition.From].Loop ||
						layer.States[*transition.From].Blend.empty()))
						throw std::runtime_error(std::format("line {}: 'at end' needs a state that plays once", named.Line));
					layer.Transitions.push_back(std::move(transition));
				}
				m_Transitions.clear();
				// A step may reach a clip's last events and then begin another at its first.
				std::size_t most = 0;
				for (const auto& state : layer.States)
					for (const auto& clip : state.Blend)
						most = std::max(most, clip.Events.size());
				m_Graph.MostEvents += static_cast<std::uint32_t>(2 * most);
			}

			Graph m_Graph;
			std::vector<NamedTransition> m_Transitions;
			std::size_t m_Line = 0;
			std::size_t m_LayerLine = 0;
			// The line of a state that has not said yet what it plays; 0 for none.
			std::size_t m_StateLine = 0;
			bool m_Header = false;
			bool m_InState = false;
			bool m_InBlend = false;
		};
	}

	AnimationGraph ParseAnimationGraph(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		return Parser().Parse(bytes, PathToUtf8(path));
	}
}
