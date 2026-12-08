// The heads-up display: score, best, time and drones, and the start and game-over banners.

#include "ArenaSystems.hpp"
#include "ArenaUi.hpp"

#include <format>
#include <string>
#include <string_view>

namespace Arena
{
	void HudSystem(SystemContext& context)
	{
		const auto* run = context.World.Single<const ArenaRunComponent>();
		if (!run || Swarm(context))
			return;
		HudModel model;
		model.Score = run->Score;
		model.Best = run->Best;
		model.Drones = run->Drones;
		model.Time = run->Time;
		// The pause menu replaces the banners; the HUD is declared after it and would cover it.
		const bool paused = context.Services.IsSimulationPaused();
		model.Starting = !paused && run->State == RunState::Starting;
		model.Over = !paused && run->State == RunState::Over;
		model.NewBest = model.Over && IsNewBest(*run);
		model.FellOut = run->End == RunEnd::FellOut;
		DrawHud(context.Ui, model);
	}

	void DrawHud(Raven::UI::Ui& ui, const HudModel& model)
	{
		using namespace Raven::UI;
		Style corner;
		corner.Absolute = true;
		corner.Start = 24.0f;
		corner.Top = 24.0f;
		corner.Padding = Symmetric(16.0f, 12.0f);
		corner.Gap = 2.0f;
		corner.Background = PanelColor;
		corner.CornerRadius = 8.0f;
		ui.Begin("Hud", corner);
		// Shown through the string tables (UiText): the key is the English text, numbers are its arguments.
		const auto score = std::to_string(model.Score);
		const auto best = std::to_string(model.Best);
		const auto seconds = static_cast<int>(model.Time);
		const auto minutes = std::to_string(seconds / 60);
		const auto secondsInMinute = std::format("{:02}", seconds % 60);
		const auto drones = std::to_string(model.Drones);
		const std::string_view scoreArgs[]{ score };
		const std::string_view bestArgs[]{ best };
		const std::string_view timeArgs[]{ minutes, secondsInMinute };
		const std::string_view droneArgs[]{ drones };
		const std::string_view resultArgs[]{ score, best };
		ui.Text("Score", UiText{ "Score {0}", scoreArgs }, TextStyle(28.0f, AccentColor));
		ui.Text("Best", UiText{ "Best {0}", bestArgs }, TextStyle(16.0f, MutedColor));
		ui.Text("Time", UiText{ "Time {0}:{1}", timeArgs }, TextStyle(16.0f, MutedColor));
		ui.Text("Drones", UiText{ "Drones {0}", droneArgs }, TextStyle(16.0f, MutedColor));
		ui.End();

		if (!model.Starting && !model.Over)
			return;
		ui.Begin("Banner", CenteredPanel());
		Style banner;
		banner.Padding = Symmetric(28.0f, 16.0f);
		banner.Background = PanelColor;
		banner.CornerRadius = 10.0f;
		banner.Align = Place::Center;
		banner.Gap = 6.0f;
		ui.Begin("Card", banner);
		if (model.Starting)
			ui.Text("Title", UiText{ "Get ready" }, TextStyle(32.0f));
		else
		{
			ui.Text("Title", UiText{ model.FellOut ? "Fell out of the arena" : "Caught by a drone" }, TextStyle(32.0f));
			ui.Text("Result", UiText{ model.NewBest ? "Score {0} - a new best!" : "Score {0}   Best {1}", resultArgs },
				TextStyle(18.0f, model.NewBest ? AccentColor : MutedColor));
		}
		ui.End();
		ui.End();
	}
}
