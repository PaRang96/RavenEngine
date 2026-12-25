#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace Raven
{
	// The player's graphics settings in their profile (docs/VisualQualityDesign.md, V10; FD-33): one record in the
	// text form, so people can read and fix it. The engine reads it at start-up and writes it once a frame
	// has been shown with the settings the game set (GameSession::SaveShownGraphics). The type and field names are
	// the record's keys: file format; never change. A profile without a field reads with its default.
	struct GraphicsSettingsRecord : ECS::Component
	{
		GraphicsQuality Quality = GraphicsQuality::High;
		AntiAliasing Smoothing = AntiAliasing::Temporal;
		float Sharpening = GraphicsSettings::DefaultSharpening;
		// What the player asked for, so automatic stays automatic: never a scale the renderer chose.
		float RenderScale = GraphicsSettings::AutomaticRenderScale;

		RAVEN_COMPONENT(Raven::GraphicsSettingsRecord, Quality, Smoothing, Sharpening, RenderScale);
	};

	inline constexpr std::string_view GraphicsSettingsFile = "Graphics";

	// `replacement` with every field the command line named kept from `current`. Each flag is true when the command
	// line named that field.
	inline GraphicsSettings KeepCommandLineSettings(const GraphicsSettings& current, const GraphicsSettings& replacement,
		bool quality, bool antiAliasing, bool sharpening, bool renderScale) noexcept
	{
		auto settings = replacement;
		if (quality)
			settings.Quality = current.Quality;
		if (antiAliasing)
			settings.Smoothing = current.Smoothing;
		if (sharpening)
			settings.Sharpening = current.Sharpening;
		if (renderScale)
			settings.RenderScale = current.RenderScale;
		return settings;
	}

	// The words a project file's `graphics-defaults` record uses, in enum order.
	inline constexpr std::array<std::string_view, 3> GraphicsQualityWords{ "low", "medium", "high" };
	inline constexpr std::array<std::string_view, 3> AntiAliasingWords{ "taa", "smaa", "none" };

	template<typename Enum, std::size_t Count>
	std::optional<Enum> FindGraphicsWord(const std::array<std::string_view, Count>& words, std::string_view word)
	{
		for (std::size_t index = 0; index < Count; ++index)
			if (words[index] == word)
				return static_cast<Enum>(index);
		return std::nullopt;
	}

	// `graphics-defaults <low|medium|high> <taa|smaa|none> <sharpening 0-1>` (V10 joint review): a game's starting
	// graphics settings. A player's saved settings and the command line replace them.
	inline std::string FormatGraphicsDefaults(const GraphicsSettings& settings)
	{
		return std::format("graphics-defaults {} {} {}\n", GraphicsQualityWords[static_cast<std::size_t>(settings.Quality)],
			AntiAliasingWords[static_cast<std::size_t>(settings.Smoothing)], settings.Sharpening);
	}
}
