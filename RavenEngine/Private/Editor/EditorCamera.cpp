#include "Editor/EditorCamera.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Raven
{
	namespace
	{
		// Radians per pixel of cursor movement when looking or orbiting.
		constexpr float TurnPerPixel = 0.004f;
		// Short of straight up or down, where the view's up would be undefined.
		constexpr float MaxPitch = 1.55f;
		// Per wheel step: zoom keeps this much of the distance, and the fly speed grows by this much.
		constexpr float ZoomStep = 0.85f;
		constexpr float SpeedStep = 1.2f;
		constexpr float MinDistance = 0.05f;
		constexpr float MaxDistance = 5000.0f;
		// Framing leaves a margin around the framed sphere.
		constexpr float FrameMargin = 1.1f;
		constexpr Vec3 WorldUp{ 0.0f, 0.0f, 1.0f };

		bool IsUsable(Vec3 value) noexcept
		{
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}
	}

	Vec3 EditorCamera::GetForward() const noexcept
	{
		switch (m_Mode)
		{
		case EditorViewMode::Top: return { 0.0f, 0.0f, -1.0f };
		case EditorViewMode::Front: return { 0.0f, 1.0f, 0.0f };
		case EditorViewMode::Side: return { -1.0f, 0.0f, 0.0f };
		case EditorViewMode::Perspective: break;
		}
		const float level = std::cos(m_Pitch);
		return { std::sin(m_Yaw) * level, std::cos(m_Yaw) * level, std::sin(m_Pitch) };
	}

	Vec3 EditorCamera::GetUp() const noexcept
	{
		// The view's up before LookAtRH squares it to the forward direction.
		return m_Mode == EditorViewMode::Top ? Vec3{ 0.0f, 1.0f, 0.0f } : WorldUp;
	}

	Vec3 EditorCamera::GetRight() const noexcept
	{
		return Normalize(Cross(GetForward(), GetUp()));
	}

	Vec3 EditorCamera::GetEye() const noexcept
	{
		// An orthographic view stands far back, so the whole scene lies in front of its near plane.
		const float distance = m_Mode == EditorViewMode::Perspective ? m_Distance : FarPlane * 0.5f;
		return m_Pivot - GetForward() * distance;
	}

	float EditorCamera::GetPixelSize(std::uint32_t viewHeight) const noexcept
	{
		const float height = m_Mode == EditorViewMode::Perspective ? 2.0f * m_Distance * std::tan(VerticalFov * 0.5f) :
			m_OrthographicHeight;
		return height / static_cast<float>(std::max(viewHeight, 1u));
	}

	void EditorCamera::PlaceAt(Vec3 eye, Vec3 forward)
	{
		const float length = std::sqrt(Dot(forward, forward));
		const Vec3 direction = IsUsable(forward) && length > 0.0f ? forward * (1.0f / length) : Vec3{ 0.0f, 1.0f, 0.0f };
		m_Mode = EditorViewMode::Perspective;
		m_Yaw = std::atan2(direction.X, direction.Y);
		m_Pitch = std::clamp(std::asin(std::clamp(direction.Z, -1.0f, 1.0f)), -MaxPitch, MaxPitch);
		m_Distance = 10.0f;
		m_Pivot = (IsUsable(eye) ? eye : Vec3{}) + GetForward() * m_Distance;
		m_Cut = true;
	}

	void EditorCamera::Navigate(const EditorCameraInput& input)
	{
		const bool perspective = m_Mode == EditorViewMode::Perspective;
		const float turnX = input.CursorX * TurnPerPixel;
		const float turnY = input.CursorY * TurnPerPixel;
		if (perspective && input.Look)
		{
			// Turning where it stands: the eye stays, and the pivot swings around it.
			const Vec3 eye = GetEye();
			m_Yaw += turnX;
			m_Pitch = std::clamp(m_Pitch - turnY, -MaxPitch, MaxPitch);
			m_Pivot = eye + GetForward() * m_Distance;
		}
		else if (perspective && input.Orbit)
		{
			m_Yaw += turnX;
			m_Pitch = std::clamp(m_Pitch - turnY, -MaxPitch, MaxPitch);
		}
		// Panning drags the pivot's plane with the cursor; an orthographic view also pans with the right button, as it
		// does not turn.
		if (input.Pan || (!perspective && (input.Look || input.Orbit)))
		{
			const float size = GetPixelSize(input.ViewHeight);
			const Vec3 up = Cross(GetRight(), GetForward());
			m_Pivot = m_Pivot - GetRight() * (input.CursorX * size) + up * (input.CursorY * size);
		}
		if (input.Look)
		{
			// While looking, the wheel sets the fly speed and the fly keys move the camera.
			if (input.Wheel != 0.0f)
				m_FlySpeed = std::clamp(m_FlySpeed * std::pow(SpeedStep, input.Wheel), MinFlySpeed, MaxFlySpeed);
			const Vec3 up = perspective ? WorldUp : Cross(GetRight(), GetForward());
			const Vec3 forward = perspective ? GetForward() : Vec3{};
			const Vec3 move = GetRight() * input.Fly.X + forward * input.Fly.Y + up * input.Fly.Z;
			const float seconds = std::isfinite(input.Seconds) ? std::clamp(input.Seconds, 0.0f, 0.25f) : 0.0f;
			if (IsUsable(move))
				m_Pivot = m_Pivot + move * (m_FlySpeed * seconds);
		}
		else if (input.Wheel != 0.0f && std::isfinite(input.Wheel))
		{
			const float scale = std::pow(ZoomStep, input.Wheel);
			if (perspective)
				m_Distance = std::clamp(m_Distance * scale, MinDistance, MaxDistance);
			else
				m_OrthographicHeight = std::clamp(m_OrthographicHeight * scale, MinDistance, MaxDistance);
		}
		if (!IsUsable(m_Pivot))
			m_Pivot = {};
	}

	void EditorCamera::Frame(Vec3 minimum, Vec3 maximum)
	{
		if (!IsUsable(minimum) || !IsUsable(maximum))
			return;
		const Vec3 half = (maximum - minimum) * 0.5f;
		const float radius = std::max(std::sqrt(Dot(half, half)), 0.25f) * FrameMargin;
		m_Pivot = minimum + half;
		m_Distance = std::clamp(radius / std::sin(VerticalFov * 0.5f), MinDistance, MaxDistance);
		m_OrthographicHeight = std::clamp(radius * 2.0f, MinDistance, MaxDistance);
		m_Cut = true;
	}

	void EditorCamera::SetMode(EditorViewMode mode)
	{
		if (mode == m_Mode)
			return;
		// The orthographic views keep the scale the perspective one shows at the pivot, and the way back keeps theirs.
		if (m_Mode == EditorViewMode::Perspective)
			m_OrthographicHeight = 2.0f * m_Distance * std::tan(VerticalFov * 0.5f);
		else if (mode == EditorViewMode::Perspective)
			m_Distance = std::clamp(m_OrthographicHeight * 0.5f / std::tan(VerticalFov * 0.5f), MinDistance, MaxDistance);
		m_Mode = mode;
		m_Cut = true;
	}

	CameraView EditorCamera::GetView(float aspect) const
	{
		const Vec3 eye = GetEye();
		CameraView view;
		view.View = LookAtRH(eye, eye + GetForward(), GetUp());
		view.Projection = m_Mode == EditorViewMode::Perspective ?
			PerspectiveVulkanRH(VerticalFov, aspect, NearPlane, FarPlane) :
			OrthographicVulkanRH(m_OrthographicHeight, aspect, NearPlane, FarPlane);
		return view;
	}

	CameraView EditorCamera::TakeView(float aspect)
	{
		auto view = GetView(aspect);
		view.Cut = std::exchange(m_Cut, false);
		return view;
	}
}
