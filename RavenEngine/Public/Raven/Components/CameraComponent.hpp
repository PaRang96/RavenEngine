#pragma once

#include "Raven/Assets/AssetRef.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Renderer/CameraView.hpp"

#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace Raven::ECS
{
	// Stored in scene files: values are pinned and only appended (docs/DataModelDesign.md, FD-10).
	enum class CameraProjectionMode : std::uint8_t
	{
		Perspective = 0,
		Orthographic = 1,
	};

	// How the camera sets its exposure (docs/VisualQualityDesign.md, V5). Pinned values, only appended.
	enum class CameraExposureMode : std::uint8_t
	{
		// ExposureEv100 as set.
		Manual = 0,
		// Adapts to the scene's brightness like an eye, within the limits, offset by ExposureCompensation.
		Automatic = 1,
	};

	// How the camera turns light into display colors (docs/VisualQualityDesign.md, V5, T12). Pinned values.
	enum class CameraToneMapper : std::uint8_t
	{
		// Bright colors roll off softly toward white, keeping their hue (Blender's default since 4.0).
		AgX = 0,
		// Colors below the highlights stay exactly as authored (Khronos PBR Neutral), for products and UI art.
		Neutral = 1,
		// The film industry's look, with more contrast and saturation (ACES, Hill's fit).
		Aces = 2,
	};

	struct CameraComponent : Component
	{
		CameraProjectionMode ProjectionMode = CameraProjectionMode::Perspective;

		float VerticalFovRadians = std::numbers::pi_v<float> / 3.0f;
		// Full visible height in world units.
		float OrthographicHeight = 6.0f;

		float NearPlane = 0.1f;
		float FarPlane = 100.0f;
		// Exposure in EV100 (docs/VisualQualityDesign.md, V-D): about 15 in sunlight, 12 overcast, 7 indoors,
		// 0 on a moonlit night. Higher values make the image darker, as on a real camera.
		float ExposureEv100 = 15.0f;

		// The look (docs/VisualQualityDesign.md, V5).
		CameraExposureMode ExposureMode = CameraExposureMode::Manual;
		// Automatic exposure: added EV, the EV100 range it stays in, and the seconds it takes to adapt most of
		// the way, as an eye does.
		float ExposureCompensation = 0.0f;
		float AutoExposureMinEv100 = -4.0f;
		float AutoExposureMaxEv100 = 18.0f;
		float AdaptationSeconds = 1.0f;
		CameraToneMapper ToneMapper = CameraToneMapper::AgX;
		// 1 keeps the image as lit; above it, darks get darker and lights lighter around middle grey.
		float Contrast = 1.0f;
		// 0 is grey, 1 as lit, above 1 more colorful.
		float Saturation = 1.0f;
		// The color temperature in kelvin that appears white, as on a camera: set it to the light's to neutralize
		// that light's tint; lower values cool the image, higher ones warm it.
		float WhiteBalance = 6500.0f;
		// A color grading table, as a linear texture of N slices of N x N side by side (N^2 wide, N high),
		// applied to display colors; none leaves them as they are.
		AssetRef<TextureAsset> GradingTable;
		// The share of light the lens spreads into a soft glow around bright areas (docs/VisualQualityDesign.md, V8):
		// 0 for none, about 0.04 for a clean modern lens, 0.1 and more for a hazy or dreamy look. The glow takes its
		// light from the image, so a stronger glow does not brighten the picture.
		float BloomStrength = 0.04f;

		RAVEN_COMPONENT(Raven::ECS::CameraComponent,
			ProjectionMode, VerticalFovRadians, OrthographicHeight,
			NearPlane, FarPlane, ExposureEv100, ExposureMode, ExposureCompensation, AutoExposureMinEv100,
			AutoExposureMaxEv100, AdaptationSeconds, ToneMapper, Contrast, Saturation, WhiteBalance, GradingTable, BloomStrength);
		RAVEN_COMPONENT_DISPLAY(
			Field("ProjectionMode").Label("Projection").Choices("Perspective, Orthographic"),
			Field("VerticalFovRadians").Label("Vertical field of view").Angle().Range(1.0, 179.0).Step(1.0),
			Field("OrthographicHeight").Label("Orthographic height").Unit("m").Range(0.01, 100'000.0),
			Field("NearPlane").Label("Near plane").Unit("m").Range(0.001, 1'000.0),
			Field("FarPlane").Label("Far plane").Unit("m").Range(0.01, 1'000'000.0),
			Field("ExposureEv100").Label("Exposure").Unit("EV100").Range(-10.0, 25.0).Step(0.1),
			Field("ExposureMode").Label("Exposure mode").Choices("Manual, Automatic"),
			Field("ExposureCompensation").Label("Exposure compensation").Unit("EV").Range(-10.0, 10.0).Step(0.1),
			Field("AutoExposureMinEv100").Label("Automatic exposure minimum").Unit("EV100").Range(-10.0, 25.0).Step(0.1),
			Field("AutoExposureMaxEv100").Label("Automatic exposure maximum").Unit("EV100").Range(-10.0, 25.0).Step(0.1),
			Field("AdaptationSeconds").Label("Adaptation time").Unit("s").Range(0.0, 30.0),
			Field("ToneMapper").Label("Tone mapper").Choices("AgX, Neutral, ACES"),
			Field("Contrast").Range(0.0, 2.0).Slider(),
			Field("Saturation").Range(0.0, 2.0).Slider(),
			Field("WhiteBalance").Label("White balance").Unit("K").Range(1'000.0, 20'000.0).Step(100.0),
			Field("GradingTable").Label("Grading table"),
			Field("BloomStrength").Label("Bloom strength").Range(0.0, 1.0).Slider());

		Mat4 GetProjection(float aspect) const
		{
			switch (ProjectionMode)
			{
			case CameraProjectionMode::Perspective:
				return PerspectiveVulkanRH(VerticalFovRadians, aspect, NearPlane, FarPlane);
			case CameraProjectionMode::Orthographic:
				return OrthographicVulkanRH(OrthographicHeight, aspect, NearPlane, FarPlane);
			}
			throw std::invalid_argument("Unknown camera projection mode");
		}
	};

	// Marks the camera the engine draws the scene from (docs/DataModelDesign.md, FD-12). Moving it
	// to another entity switches the view; without one, the scene's first camera is used.
	struct ActiveCameraComponent : Component
	{
		RAVEN_COMPONENT(Raven::ECS::ActiveCameraComponent);
	};
}
