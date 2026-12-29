#include "Core/AnimationPanel.hpp"

#include "Animation/AnimationGraph.hpp"
#include "Animation/Animators.hpp"
#include "Raven/Assets/AssetCatalog.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/UI/Ui.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace Raven
{
	namespace
	{
		// More would not fit beside the scene.
		constexpr std::size_t MostCharacters = 3;
		constexpr std::chrono::milliseconds ShowEventsFor{ 2000 };

		UI::Style PanelStyle()
		{
			UI::Style panel;
			panel.Absolute = true;
			panel.Padding = UI::All(10.0f);
			panel.Gap = 2.0f;
			panel.Background = UI::Rgba(0x101418E0);
			panel.CornerRadius = 6.0f;
			return panel;
		}

		std::string NameOf(const AnimationGraph::Layer& layer, std::uint64_t name)
		{
			const auto state = std::ranges::find(layer.States, name, &AnimationGraph::State::Name);
			return state == layer.States.end() ? "-" : state->Text;
		}

		std::string DescribeLayer(const AnimationGraph::Layer& layer, const ECS::AnimationGraphComponent& states, std::size_t index)
		{
			auto line = std::format("{}: {}  {:.0f} %, {:.2f} s", layer.Text, NameOf(layer, states.States[index]),
				states.Phases[index] * 100.0f, states.Elapsed[index]);
			if (states.FadeStates[index] != 0 && states.FadeLengths[index] > 0.0f)
				line += std::format("  (from {}, {:.0f} % done)", NameOf(layer, states.FadeStates[index]),
					100.0f * states.FadeElapsed[index] / states.FadeLengths[index]);
			return line;
		}

		std::string DescribeParameters(const AnimationGraph& graph, const ECS::AnimationGraphComponent& states)
		{
			std::string line;
			for (const auto& parameter : graph.Parameters)
			{
				const auto place = std::ranges::find(states.Names, parameter.Name);
				const float value = place == states.Names.end() ? parameter.Default :
					states.Values[static_cast<std::size_t>(place - states.Names.begin())];
				line += (line.empty() ? "" : "   ") + parameter.Text;
				line += parameter.Kind == AnimationGraph::ParameterKind::Number ? std::format(" {:.2f}", value) :
					parameter.Kind == AnimationGraph::ParameterKind::Flag ? (value != 0.0f ? " on" : " off") :
					(value > 0.0f ? " fired" : " -");
			}
			return line;
		}

		// An event is known by its hash; the graph has its text.
		std::string EventText(const AnimationGraph& graph, AnimationName name)
		{
			for (const auto& layer : graph.Layers)
				for (const auto& state : layer.States)
					for (const auto& clip : state.Blend)
						for (const auto& event : clip.Events)
							if (event.Name == name.Value)
								return event.Text;
			return "?";
		}
	}

	void AnimationPanel::Collect(const AnimationEvents& events)
	{
		const auto now = Clock::now();
		std::erase_if(m_Events, [&](const Sent& sent) { return now - sent.Time > ShowEventsFor; });
		for (const auto& event : events.Events)
			m_Events.push_back({ event, now });
	}

	void AnimationPanel::Draw(UI::Ui& ui, const Scene& scene, ECS::Registry& registry, const AssetCatalog& catalog, Vec3 eye)
	{
		std::vector<std::pair<float, ECS::Entity>> nearest;
		registry.View<const ECS::AnimatorComponent, const ECS::WorldTransformComponent>().Each([&](ECS::Entity entity,
			const ECS::AnimatorComponent&, const ECS::WorldTransformComponent& placed)
		{
			if (!scene.Owns(entity))
				return;
			const Vec3 away{ placed.World(0, 3) - eye.X, placed.World(1, 3) - eye.Y, placed.World(2, 3) - eye.Z };
			nearest.push_back({ Dot(away, away), entity });
		});
		const auto shown = std::min(nearest.size(), MostCharacters);
		std::ranges::partial_sort(nearest, nearest.begin() + static_cast<std::ptrdiff_t>(shown), {},
			&std::pair<float, ECS::Entity>::first);
		auto panel = PanelStyle();
		panel.Start = 12.0f;
		panel.Top = 12.0f;
		panel.Width = 440.0f;
		ui.Begin("Animation", panel);
		UI::Style title, line;
		title.FontSize = line.FontSize = 13.0f;
		title.TextColor = UI::Rgba(0x9AD0FFFF);
		if (shown == 0)
			ui.Text("None", "No animated characters here", title);
		const auto now = Clock::now();
		for (std::size_t index = 0; index < shown; ++index)
		{
			const auto entity = nearest[index].second;
			const auto& animator = *registry.TryGet<const ECS::AnimatorComponent>(entity);
			const auto* states = registry.TryGet<const ECS::AnimationGraphComponent>(entity);
			const auto* lease = states && states->Graph.IsValid() ? scene.FindAsset(states->Graph.Id) : nullptr;
			const auto* graph = lease ? lease->GetAnimationGraph().get() : nullptr;
			ui.BeginKey("Character", index, {});
			ui.Text("Name", scene.GetLabel(entity), title);
			if (!graph)
			{
				const auto* record = catalog.Find(animator.Clip.Id);
				const auto& clip = FindClip(scene, animator.Clip.Id);
				ui.Text("Clip", record ? std::format("{}  {:.2f} of {:.2f} s", record->Part, animator.Time,
					clip ? clip->Compressed.Duration() : 0.0f) : "Rest pose", line);
				ui.End();
				continue;
			}
			for (std::size_t layer = 0; layer < graph->Layers.size(); ++layer)
			{
				ui.BeginKey("Layer", layer, {});
				ui.Text("State", DescribeLayer(graph->Layers[layer], *states, layer), line);
				ui.End();
			}
			if (!graph->Parameters.empty())
				ui.Text("Parameters", DescribeParameters(*graph, *states), line);
			std::string events;
			const auto id = scene.GetRef(entity);
			for (auto sent = m_Events.rbegin(); sent != m_Events.rend(); ++sent)
				if (sent->Event.Entity.Id == id.Id)
					events += std::format("{}{} {:.1f} s ago", events.empty() ? "" : ", ", EventText(*graph, sent->Event.Name),
						std::chrono::duration<float>(now - sent->Time).count());
			ui.Text("Events", "Events: " + (events.empty() ? std::string("-") : events), line);
			ui.End();
		}
		ui.End();
	}

	void DrawPreviewLine(UI::Ui& ui, std::string_view line, std::string_view keys)
	{
		auto panel = PanelStyle();
		panel.End = 12.0f;
		panel.Top = 12.0f;
		panel.Width = 440.0f;
		ui.Begin("AnimationPreview", panel);
		UI::Style text;
		text.FontSize = 14.0f;
		ui.Text("Clip", line, text);
		text.FontSize = 12.0f;
		text.TextColor = UI::Rgba(0x9AD0FFFF);
		ui.Text("Keys", keys, text);
		ui.End();
	}
}
