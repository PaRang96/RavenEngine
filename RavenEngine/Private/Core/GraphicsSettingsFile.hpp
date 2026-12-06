#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include <string_view>

namespace Raven
{
	// The player's graphics settings in their profile (docs/VisualQualityDesign.md, V10; FD-33): one record in the
	// text form, so people can read and fix it. The engine reads it at start-up and writes it when the game sets
	// the settings.
	struct GraphicsSettingsRecord : ECS::Component
	{
		GraphicsQuality Quality = GraphicsQuality::High;
		AntiAliasing Smoothing = AntiAliasing::Temporal;
		float Sharpening = GraphicsSettings::DefaultSharpening;

		RAVEN_COMPONENT(Raven::GraphicsSettingsRecord, Quality, Smoothing, Sharpening);
	};

	inline constexpr std::string_view GraphicsSettingsFile = "Graphics";
}
