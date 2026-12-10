#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Renderer/CameraView.hpp"

#include <cstdint>
#include <numbers>

namespace Raven
{
	// The editor's views (docs/EditorDesign.md, section 3.5): a perspective one to move around in, and three orthographic
	// ones along the world's axes. Raven's world is Z-up with Y forward.
	enum class EditorViewMode : std::uint8_t
	{
		Perspective,
		// Looking down the Z axis, Y up the screen.
		Top,
		// Looking along +Y, Z up.
		Front,
		// Looking along -X, Z up.
		Side,
	};

	// One frame's navigation (docs/EditorDesign.md, 7a), from the editor context's actions and the mouse.
	struct EditorCameraInput
	{
		// Held: the right button looks and flies, Alt with the left button orbits the pivot, the middle button pans.
		bool Look = false;
		bool Orbit = false;
		bool Pan = false;
		// The cursor's movement in pixels, Y down, and the wheel's in steps, up positive.
		float CursorX = 0.0f;
		float CursorY = 0.0f;
		float Wheel = 0.0f;
		// Flying while looking: right, forward and up, each from -1 to 1.
		Vec3 Fly{};
		float Seconds = 0.0f;
		// The view rectangle's height in pixels: a pan moves the pivot's plane with the cursor.
		std::uint32_t ViewHeight = 1;
	};

	// The editor's camera (docs/EditorDesign.md, section 3.5): not an entity, so moving it never changes the scene. It
	// looks at a pivot from a distance; looking turns it where it stands, orbiting turns it around the pivot.
	class EditorCamera
	{
	public:
		static constexpr float VerticalFov = std::numbers::pi_v<float> / 3.0f;
		static constexpr float NearPlane = 0.05f;
		static constexpr float FarPlane = 10000.0f;
		static constexpr float MinFlySpeed = 0.1f;
		static constexpr float MaxFlySpeed = 1000.0f;

		// Stands at eye looking along forward, with the pivot ahead; a forward without length looks along +Y.
		RAVEN_API void PlaceAt(Vec3 eye, Vec3 forward);
		RAVEN_API void Navigate(const EditorCameraInput& input);
		// Frames a world box: the sphere around it fills the view, centred on the pivot.
		RAVEN_API void Frame(Vec3 minimum, Vec3 maximum);
		RAVEN_API void SetMode(EditorViewMode mode);
		EditorViewMode GetMode() const noexcept { return m_Mode; }
		// Metres per second while flying.
		float GetFlySpeed() const noexcept { return m_FlySpeed; }
		Vec3 GetPivot() const noexcept { return m_Pivot; }
		RAVEN_API Vec3 GetEye() const noexcept;
		RAVEN_API Vec3 GetForward() const noexcept;
		// The view for a view rectangle of this aspect, as it is now.
		RAVEN_API CameraView GetView(float aspect) const;
		// The same, taken for drawing: a cut after a jump (a new view mode, framing, placing), so
		// temporal anti-aliasing does not blend the old view in.
		RAVEN_API CameraView TakeView(float aspect);

	private:
		Vec3 GetUp() const noexcept;
		Vec3 GetRight() const noexcept;
		// World units per pixel on the pivot's plane.
		float GetPixelSize(std::uint32_t viewHeight) const noexcept;

		EditorViewMode m_Mode = EditorViewMode::Perspective;
		Vec3 m_Pivot{};
		float m_Distance = 10.0f;
		// Perspective only: turned right from +Y, and up from level, in radians.
		float m_Yaw = 0.0f;
		float m_Pitch = -0.3f;
		float m_FlySpeed = 5.0f;
		// Orthographic only: the visible height in world units.
		float m_OrthographicHeight = 10.0f;
		bool m_Cut = true;
	};
}
