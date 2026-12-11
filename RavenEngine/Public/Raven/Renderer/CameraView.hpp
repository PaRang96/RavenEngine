#pragma once

#include "Raven/Math/Transform.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>

namespace Raven
{
	// Derived values for one rendered view.
	struct CameraView
	{
		Mat4 View;
		Mat4 Projection;
		// A camera cut (docs/VisualQualityDesign.md, V10): this view does not follow the last one, so temporal
		// anti-aliasing starts again instead of blending in what the last view saw.
		bool Cut = false;
	};

	// A rectangle of a drawable in pixels, from its top-left corner: the view rectangle the scene is drawn into
	// (docs/EditorDesign.md, section 3.5).
	struct ViewRect
	{
		std::uint32_t X = 0;
		std::uint32_t Y = 0;
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;

		bool operator==(const ViewRect&) const = default;
	};

	struct ViewPoint
	{
		double X = 0.0;
		double Y = 0.0;
	};

	// A point of the framebuffer input reports, in its pixels from the top left, as a pixel position in the view
	// rectangle of the drawable, with the pixel's centre at +0.5; empty outside the rectangle. The framebuffer and the
	// drawable differ in size only while a resize is under way.
	inline std::optional<ViewPoint> FramebufferPointToView(double x, double y, std::uint32_t framebufferWidth,
		std::uint32_t framebufferHeight, std::uint32_t drawableWidth, std::uint32_t drawableHeight, const ViewRect& view)
	{
		if (framebufferWidth == 0 || framebufferHeight == 0 || !(x >= 0.0 && x < framebufferWidth && y >= 0.0 &&
			y < framebufferHeight))
			return std::nullopt;
		const double pixelX = (std::floor(x) + 0.5) * drawableWidth / framebufferWidth - view.X;
		const double pixelY = (std::floor(y) + 0.5) * drawableHeight / framebufferHeight - view.Y;
		if (!(pixelX >= 0.0 && pixelX < view.Width && pixelY >= 0.0 && pixelY < view.Height))
			return std::nullopt;
		return ViewPoint{ pixelX, pixelY };
	}

	struct Ray
	{
		Vec3 Origin;
		Vec3 Direction;
	};

	// Limits a normalized world ray to the rendered camera's explicit far distance.
	inline std::optional<float> RayDistanceToFarPlane(const CameraView& camera, const Ray& ray, float farPlane)
	{
		const auto& view = camera.View;
		const double forward = -(static_cast<double>(view(2, 0)) * ray.Direction.X +
			static_cast<double>(view(2, 1)) * ray.Direction.Y + static_cast<double>(view(2, 2)) * ray.Direction.Z);
		const double origin = -(static_cast<double>(view(2, 0)) * ray.Origin.X +
			static_cast<double>(view(2, 1)) * ray.Origin.Y + static_cast<double>(view(2, 2)) * ray.Origin.Z + view(2, 3));
		if (!(forward > 0.0) || !std::isfinite(farPlane))
			return std::nullopt;
		const double distance = (farPlane - origin) / forward;
		if (!(distance >= 0.0 && distance <= std::numeric_limits<float>::max()))
			return std::nullopt;
		return static_cast<float>(distance);
	}

	// Uses a rigid view and a symmetric Raven Vulkan projection. Pixel coordinates
	// start at the top left. The ray starts on the near plane and has unit length direction.
	// Raven's projections are reverse-Z (docs/VisualQualityDesign.md, T5): depth is 1 on the near plane
	// and 0 on the far plane.
	inline std::optional<Ray> ScreenPointToRay(const CameraView& camera,
		std::uint32_t width, std::uint32_t height, double pixelX, double pixelY)
	{
		if (!(pixelX >= 0.0 && pixelX < width && pixelY >= 0.0 && pixelY < height))
			return std::nullopt;

		const Mat4& projection = camera.Projection;
		if (projection(0, 0) == 0.0f || projection(1, 1) == 0.0f || projection(2, 2) == 0.0f)
			return std::nullopt;

		// Clip Z equals clip W on the near plane (depth 1). Clip W changes with depth in perspective only.
		const float nearDenominator = projection(2, 2) - projection(3, 2);
		if (nearDenominator == 0.0f)
			return std::nullopt;
		const float nearZ = (projection(3, 3) - projection(2, 3)) / nearDenominator;
		const float nearW = projection(3, 2) * nearZ + projection(3, 3);
		const float x = static_cast<float>(2.0 * pixelX / width - 1.0) / projection(0, 0);
		const float y = static_cast<float>(2.0 * pixelY / height - 1.0) / projection(1, 1);
		const float wPerForward = -projection(3, 2);

		// The rows of the view rotation are the camera axes in world space.
		const Mat4& view = camera.View;
		const Vec3 right{ view(0, 0), view(0, 1), view(0, 2) };
		const Vec3 up{ view(1, 0), view(1, 1), view(1, 2) };
		const Vec3 back{ view(2, 0), view(2, 1), view(2, 2) };
		const Vec3 origin = right * (x * nearW - view(0, 3)) +
			up * (y * nearW - view(1, 3)) + back * (nearZ - view(2, 3));
		if (!std::isfinite(origin.X) || !std::isfinite(origin.Y) || !std::isfinite(origin.Z))
			return std::nullopt;

		const Vec3 direction = right * (x * wPerForward) +
			up * (y * wPerForward) - back;
		try
		{
			return Ray{ origin, Normalize(direction) };
		}
		catch (const std::invalid_argument&)
		{
			return std::nullopt;
		}
	}

	// The pixel of a width x height view a world point is drawn at, the inverse of ScreenPointToRay; empty behind the
	// camera. The pixel may lie outside the view.
	inline std::optional<ViewPoint> WorldPointToScreen(const CameraView& camera, std::uint32_t width, std::uint32_t height,
		Vec3 point)
	{
		const Vec4 clip = camera.Projection * (camera.View * Vec4{ point.X, point.Y, point.Z, 1.0f });
		if (!(clip.W > 0.0f))
			return std::nullopt;
		return ViewPoint{ (clip.X / clip.W + 1.0) * 0.5 * width, (clip.Y / clip.W + 1.0) * 0.5 * height };
	}

	inline Mat4 LookAtRH(Vec3 eye, Vec3 target, Vec3 up)
	{
		const Vec3 forward = Normalize(target - eye);
		const Vec3 right = Normalize(Cross(forward, up));
		const Vec3 cameraUp = Cross(right, forward);
		Mat4 result = Mat4::Identity();
		result(0, 0) = right.X;
		result(0, 1) = right.Y;
		result(0, 2) = right.Z;
		result(0, 3) = -Dot(right, eye);
		result(1, 0) = cameraUp.X;
		result(1, 1) = cameraUp.Y;
		result(1, 2) = cameraUp.Z;
		result(1, 3) = -Dot(cameraUp, eye);
		result(2, 0) = -forward.X;
		result(2, 1) = -forward.Y;
		result(2, 2) = -forward.Z;
		result(2, 3) = Dot(forward, eye);
		return result;
	}

	inline Mat4 ViewFromPoseRH(Vec3 position, Vec3 rotation)
	{
		if (!std::isfinite(position.X) || !std::isfinite(position.Y) || !std::isfinite(position.Z) ||
			!std::isfinite(rotation.X) || !std::isfinite(rotation.Y) || !std::isfinite(rotation.Z))
			throw std::invalid_argument("Invalid camera position or rotation");

		const Mat4 orientation = RotationZ(rotation.Z) * RotationY(rotation.Y) * RotationX(rotation.X);

		const Vec3 forward{
			orientation(0, 1), orientation(1, 1), orientation(2, 1)
		};

		const Vec3 up {
			orientation(0, 2), orientation(1, 2), orientation(2, 2)
		};

		const Mat4 view = LookAtRH({}, forward, up) *
			Translation({ -position.X, -position.Y, -position.Z });

		for (const auto& column : view.Columns)
			for (const float value : column)
				if (!std::isfinite(value))
					throw std::invalid_argument("Camera pose exceeds the supported numeric range");

		return view;
	}

	// Symmetric view region: verticalSize is the full visible height in world units. Reverse-Z: depth 1 on
	// the near plane, 0 on the far plane, for even precision over the whole range (T5).
	inline Mat4 OrthographicVulkanRH(float verticalSize, float aspect,
		float nearPlane, float farPlane)
	{
		if (!std::isfinite(verticalSize) || !std::isfinite(aspect) ||
			!std::isfinite(nearPlane) || !std::isfinite(farPlane) ||
			verticalSize <= 0.0f || aspect <= 0.0f || nearPlane < 0.0f || farPlane <= nearPlane)
			throw std::invalid_argument("Invalid orthographic size, aspect, or clipping planes");

		// Use double intermediates so large finite dimensions do not overflow before division.
		const double depthRange = static_cast<double>(farPlane) - nearPlane;
		const auto toFloat = [](double value)
		{
			if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
				throw std::invalid_argument("Orthographic parameters exceed the supported numeric range");
			return static_cast<float>(value);
		};
		Mat4 result = Mat4::Identity();
		result(0, 0) = toFloat(2.0 / (static_cast<double>(verticalSize) * aspect));
		// Match the perspective path's positive-height Vulkan viewport.
		result(1, 1) = toFloat(-2.0 / verticalSize);
		result(2, 2) = toFloat(1.0 / depthRange);
		result(2, 3) = toFloat(static_cast<double>(farPlane) / depthRange);
		if (result(0, 0) == 0.0f || result(1, 1) == 0.0f || result(2, 2) == 0.0f)
			throw std::invalid_argument("Orthographic parameters produce a degenerate projection");
		return result;
	}

	// Reverse-Z (T5): depth 1 on the near plane and 0 on the far plane. With a float depth buffer this
	// spreads precision evenly over distance instead of crowding it near the camera.
	inline Mat4 PerspectiveVulkanRH(float verticalFovRadians, float aspect,
		float nearPlane, float farPlane)
	{
		if (!std::isfinite(verticalFovRadians) || !std::isfinite(aspect) ||
			!std::isfinite(nearPlane) || !std::isfinite(farPlane) ||
			verticalFovRadians <= 0.0f || verticalFovRadians >= std::numbers::pi_v<float> ||
			aspect <= 0.0f || nearPlane <= 0.0f || farPlane <= nearPlane)
			throw std::invalid_argument("Invalid perspective field of view, aspect, or clipping planes");

		const float focalScale = 1.0f / std::tan(verticalFovRadians * 0.5f);
		Mat4 result;
		result(0, 0) = focalScale / aspect;
		// Positive-height Vulkan viewport: world/camera up must map toward the screen top.
		result(1, 1) = -focalScale;
		result(2, 2) = nearPlane / (farPlane - nearPlane);
		result(2, 3) = farPlane * result(2, 2);
		result(3, 2) = -1.0f;
		for (const auto& column : result.Columns)
			for (const float value : column)
				if (!std::isfinite(value))
					throw std::invalid_argument("Perspective parameters exceed the supported numeric range");
		return result;
	}
}
