#include "Renderer/SceneLightingBuild.hpp"

#include "Raven/Renderer/LightUnits.hpp"

#include <algorithm>
#include <cmath>

namespace Raven
{
	std::expected<LocalLight, const char*> MakeLocalLight(const ECS::LocalLightComponent& value, const Mat4& world) noexcept
	{
		using namespace LightLimits;
		const auto valid = [](float number, float low, float high) { return std::isfinite(number) && number >= low && number <= high; };
		if (!valid(value.Lumens, 0.0f, MaxLumens) || !valid(value.Range, MinRange, MaxRange) ||
			!valid(value.Temperature, MinKelvin, MaxKelvin) || value.Shape > ECS::LocalLightShape::Rect ||
			!valid(value.Radius, 0.0f, MaxRadius) || !valid(value.InnerAngleRadians, 0.0f, MaxConeHalfAngle) ||
			!valid(value.OuterAngleRadians, MinOuterHalfAngle, MaxConeHalfAngle) ||
			!valid(value.Width, MinPanelSize, MaxPanelSize) || !valid(value.Height, MinPanelSize, MaxPanelSize))
			return std::unexpected("A local light has a value outside its range (docs/MeshMaterials.md); it is left out until "
				"the value is fixed");
		LocalLight light;
		light.Shape = value.Shape;
		light.Position = { world(0, 3), world(1, 3), world(2, 3) };
		// A group scaled to zero or an overflowing nested scale gives a collapsed or non-finite transform (Scene keeps
		// those for its readers to skip).
		const Vec3 column{ world(0, 0), world(1, 0), world(2, 0) };
		const auto forward = TryNormalize({ world(0, 1), world(1, 1), world(2, 1) });
		const auto right = forward ? TryNormalize(column - *forward * Dot(column, *forward)) : std::nullopt;
		if (!forward || !right || !std::isfinite(light.Position.X) || !std::isfinite(light.Position.Y) ||
			!std::isfinite(light.Position.Z))
			return std::unexpected("A local light has a collapsed or non-finite transform; it is left out until its "
				"transform is fixed");
		light.Forward = *forward;
		light.Right = *right;
		light.Color = ColorFromTemperature(value.Temperature);
		light.Lumens = value.Lumens;
		light.Range = value.Range;
		light.Radius = value.Radius;
		light.InnerAngle = std::min(value.InnerAngleRadians, value.OuterAngleRadians);
		light.OuterAngle = value.OuterAngleRadians;
		light.Width = value.Width;
		light.Height = value.Height;
		light.CastShadows = value.CastShadows;
		return light;
	}

	SceneLook LookFromCamera(const ECS::CameraComponent& lens) noexcept
	{
		SceneLook look;
		look.AutoExposure = lens.ExposureMode == ECS::CameraExposureMode::Automatic;
		look.Compensation = lens.ExposureCompensation;
		look.MinEv100 = lens.AutoExposureMinEv100;
		look.MaxEv100 = lens.AutoExposureMaxEv100;
		look.AdaptationSeconds = lens.AdaptationSeconds;
		look.ToneMapper = lens.ToneMapper;
		look.Contrast = lens.Contrast;
		look.Saturation = lens.Saturation;
		look.WhiteBalance = lens.WhiteBalance;
		look.BloomStrength = lens.BloomStrength;
		return look;
	}
}
