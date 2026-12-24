#include "Core/DeveloperOverlay.hpp"

#include "Core/LogHistory.hpp"
#include "Raven/UI/Ui.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace Raven
{
	namespace
	{
		// The history the rows describe, and how often they are worked out again.
		constexpr std::chrono::seconds Window{ 1 };
		constexpr std::chrono::milliseconds RefreshEvery{ 500 };
	}

	void DrawDeveloperOverlay(UI::Ui& ui, const UiPreview& preview, const std::vector<std::string>& entries,
		bool showProblems, RenderView view)
	{
		const auto problems = showProblems ? GetRecentProblems(std::chrono::seconds(10)) : std::vector<LoggedProblem>{};
		const bool overdraw = view == RenderView::Overdraw;
		if (problems.empty() && preview.Entry < 0 && !overdraw)
			return;
		UI::Style panel;
		panel.Absolute = true;
		// Bottom-left, clear of the corners games usually use for their HUD.
		panel.Start = 12.0f;
		panel.Bottom = 12.0f;
		panel.MaxWidth = 720.0f;
		panel.Padding = UI::All(10.0f);
		panel.Gap = 4.0f;
		panel.Background = UI::Rgba(0x101418E0);
		panel.CornerRadius = 6.0f;
		ui.Begin("Diagnostics", panel);
		UI::Style line;
		line.FontSize = 14.0f;
		if (preview.Entry >= 0)
		{
			line.TextColor = UI::Rgba(0x9AD0FFFF);
			const auto& name = entries[static_cast<std::size_t>(preview.Entry)];
			ui.Text("Preview", std::format("UI preview: {} ({}/{})  scale {:.2f}{}{}   F6 next, Shift+F6 scale, "
				"Ctrl+F6 direction, Alt+F6 pseudo-locale", name, preview.Entry + 1, entries.size(),
				UiPreview::Scales[preview.Scale], preview.RightToLeft ? "  right-to-left" : "",
				preview.Pseudo ? "  pseudo-locale" : ""), line);
		}
		// The overdraw view's scale (docs/VisualQualityDesign.md, V10, T14), in the colors ToneMap.frag.hlsl draws.
		if (overdraw)
		{
			UI::Style row;
			row.Direction = UI::Flow::Row;
			row.Gap = 10.0f;
			ui.Begin("Overdraw", row);
			UI::Style step = line;
			step.Wrap = false;
			step.Shrink = 0.0f;
			struct Step
			{
				const char* Text;
				std::uint32_t Color;
			};
			constexpr Step steps[]{ { "Overdraw, times each pixel is shaded:", 0x9AD0FFFF }, { "1", 0x4073F2FF },
				{ "2", 0x33BF4CFF }, { "3", 0xFFD91AFF }, { "4", 0xFF8C1AFF }, { "5-7", 0xF23326FF },
				{ "8 or more", 0xFFFFFFFF } };
			UI::Style cell;
			cell.Shrink = 0.0f;
			for (std::size_t index = 0; index < std::size(steps); ++index)
			{
				step.TextColor = UI::Rgba(steps[index].Color);
				ui.BeginKey("Step", index, cell);
				ui.Text("Label", steps[index].Text, step);
				ui.End();
			}
			ui.End();
		}
		for (std::size_t index = 0; index < problems.size(); ++index)
		{
			const auto& problem = problems[index];
			line.TextColor = problem.Level == LogLevel::Error ? UI::Rgba(0xFF8080FF) : UI::Rgba(0xFFD27AFF);
			ui.BeginKey("Problem", index + 1, {});
			ui.Text("Message", problem.Message, line);
			ui.End();
		}
		ui.End();
	}

	void GpuTimingPanel::Toggle()
	{
		m_Shown = !m_Shown;
		m_Samples.clear();
		m_Rows.clear();
		m_Passes.clear();
	}

	void GpuTimingPanel::Add(const FrameMetrics& metrics, std::span<const std::string> passes)
	{
		// Ahead of the early return: a frame without a GPU result still has a render size.
		if (metrics.RenderWidth != 0 && metrics.RenderHeight != 0 &&
			(metrics.RenderWidth != m_RenderWidth || metrics.RenderHeight != m_RenderHeight))
		{
			m_RenderWidth = metrics.RenderWidth;
			m_RenderHeight = metrics.RenderHeight;
			m_SceneLine = std::format("Scene: {} x {}", m_RenderWidth, m_RenderHeight);
		}
		if (!m_Shown || metrics.GpuFrame == 0 || passes.empty())
			return;
		if (!std::ranges::equal(passes, m_Passes))
		{
			m_Passes.assign(passes.begin(), passes.end());
			m_Samples.clear();
			m_Rows.clear();
		}
		const auto now = Clock::now();
		Sample sample{ now, {} };
		const auto count = std::min(passes.size(), MaxTimedPasses);
		std::copy_n(metrics.GpuPasses.begin(), count, sample.Passes.begin());
		sample.Passes[MaxTimedPasses] = metrics.Gpu;
		m_Samples.push_back(sample);
		std::erase_if(m_Samples, [&](const Sample& old) { return now - old.Time > Window; });
		if (m_Rows.empty() || now - m_Refreshed >= RefreshEvery)
		{
			Refresh();
			m_Refreshed = now;
		}
	}

	void GpuTimingPanel::Refresh()
	{
		m_Rows.clear();
		std::vector<double> values;
		values.reserve(m_Samples.size());
		const auto row = [&](std::string name, std::size_t column)
		{
			values.clear();
			// NaN marks a pass the driver gave no time for, and sorting NaN is undefined.
			for (const auto& sample : m_Samples)
				if (!std::isnan(sample.Passes[column]))
					values.push_back(sample.Passes[column] * 1.0e-6);
			if (values.empty())
			{
				m_Rows.push_back({ .Name = std::move(name), .Empty = true });
				return;
			}
			std::ranges::sort(values);
			// The 95th percentile as the benchmark's summary takes it.
			const auto slow = std::min(values.size() - 1, static_cast<std::size_t>(0.95 * static_cast<double>(values.size())));
			m_Rows.push_back({ std::move(name), values[values.size() / 2], values[slow] });
		};
		if (m_Samples.empty())
			return;
		for (std::size_t pass = 0; pass < std::min(m_Passes.size(), MaxTimedPasses); ++pass)
			row(m_Passes[pass], pass);
		row("Whole frame", MaxTimedPasses);
	}

	void GpuTimingPanel::Draw(UI::Ui& ui) const
	{
		if (!m_Shown)
			return;
		UI::Style panel;
		panel.Absolute = true;
		// Bottom-right: the diagnostics take the bottom-left, and games usually keep their HUD in the top corners.
		panel.End = 12.0f;
		panel.Bottom = 12.0f;
		panel.Width = 340.0f;
		panel.Padding = UI::All(10.0f);
		panel.Gap = 2.0f;
		panel.Background = UI::Rgba(0x101418E0);
		panel.CornerRadius = 6.0f;
		ui.Begin("GpuTiming", panel);
		UI::Style line;
		line.Direction = UI::Flow::Row;
		UI::Style name;
		name.FontSize = 13.0f;
		name.Grow = 1.0f;
		name.Wrap = false;
		UI::Style value = name;
		value.Grow = 0.0f;
		value.Width = 64.0f;
		value.TextAlign = UI::TextAlignment::End;
		const auto columns = [&](std::string_view first, std::string_view typical, std::string_view slow)
		{
			ui.Text("Name", first, name);
			ui.Text("Typical", typical, value);
			ui.Text("Slow", slow, value);
		};
		name.TextColor = value.TextColor = UI::Rgba(0x9AD0FFFF);
		if (!m_SceneLine.empty())
			ui.Text("Scene", m_SceneLine, name);
		ui.Begin("Heading", line);
		columns("GPU time (ms)", "typical", "slow");
		ui.End();
		name.TextColor = value.TextColor = UI::Rgba(0xFFFFFFFF);
		if (m_Rows.empty())
			ui.Text("Waiting", "Timing the next frames...", name);
		for (std::size_t index = 0; index < m_Rows.size(); ++index)
		{
			const auto& row = m_Rows[index];
			// The whole frame's row stands apart from the passes.
			if (index + 1 == m_Rows.size())
				name.TextColor = value.TextColor = UI::Rgba(0xFFD27AFF);
			ui.BeginKey("Pass", index, line);
			if (row.Empty)
				columns(row.Name, "-", "-");
			else
				columns(row.Name, std::format("{:.2f}", row.Typical), std::format("{:.2f}", row.Slow));
			ui.End();
		}
		ui.End();
	}
}
