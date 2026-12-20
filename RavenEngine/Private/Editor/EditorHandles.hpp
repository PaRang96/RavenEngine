#pragma once

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Renderer/CameraView.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace Raven
{
	// The scene view's tools (docs/EditorDesign.md, section 3.5): one at a time.
	enum class EditorTool : std::uint8_t
	{
		Select,
		Move,
		Rotate,
		Scale,
	};

	// The axes the move and rotate handles follow; the scale handle always follows the entity's own.
	enum class HandleSpace : std::uint8_t
	{
		World,
		Local,
	};

	// A part of a handle under the cursor. Planes are named by the axis they face: PlaneZ moves along X and Y.
	enum class HandlePart : std::uint8_t
	{
		None,
		AxisX,
		AxisY,
		AxisZ,
		PlaneX,
		PlaneY,
		PlaneZ,
		// The scale handle's middle: all three axes at once.
		Center,
	};

	// The camera a handle is drawn with and hit-tested against: the view rectangle's size in pixels.
	struct HandleView
	{
		CameraView Camera;
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		// Pixels per point of the display (the window's content scale), so handles keep their size in points.
		float PixelScale = 1.0f;
	};

	// Where a handle stands: the active entity's position, and the unit axes it moves along.
	struct HandleFrame
	{
		Vec3 Origin{};
		std::array<Vec3, 3> Axes{ Vec3{ 1.0f, 0.0f, 0.0f }, Vec3{ 0.0f, 1.0f, 0.0f }, Vec3{ 0.0f, 0.0f, 1.0f } };
		// The world's axes: moves snap to the world's grid rather than by steps from the start.
		bool WorldAligned = true;
	};

	// One drawn piece of a handle: a polyline in world space. Filled pieces are hit anywhere inside, the rest near
	// their lines.
	struct HandleShape
	{
		HandlePart Part = HandlePart::None;
		std::vector<Vec3> Points;
		bool Closed = false;
		bool Filled = false;
	};

	// Snapping steps; zero leaves that kind unsnapped.
	struct HandleSnap
	{
		float Move = 0.0f;
		float RotateRadians = 0.0f;
		float Scale = 0.0f;
	};

	// What a drag has done since it started, about the frame's origin.
	struct HandleChange
	{
		Vec3 Move{};
		Quat Rotate{};
		// Factors along each entity's own axes.
		Vec3 Scale{ 1.0f, 1.0f, 1.0f };
	};

	// An entity a drag changes, as it was when the drag started.
	struct HandleTarget
	{
		ECS::TransformComponent Local;
		Mat4 World = Mat4::Identity();
		// Identity for an entity at the scene root.
		Mat4 ParentWorld = Mat4::Identity();
	};

	// The move, rotate and scale handles' shapes, hit-testing and arithmetic (docs/EditorDesign.md, section 3.5). They
	// keep their size on the screen and are hit-tested in the view rectangle's pixels.
	namespace EditorHandles
	{
		// An axis's length on the screen, in points.
		inline constexpr float AxisPoints = 100.0f;
		// The rotate handle's rings' radius, in points.
		inline constexpr float RingPoints = 90.0f;
		// How near the cursor must be to a handle's line, in points.
		inline constexpr float HitPoints = 8.0f;

		// The frame of an entity placed by `world`: its position, with the world's axes or its own (made orthonormal;
		// the world's when they collapsed).
		RAVEN_API HandleFrame MakeFrame(const Mat4& world, HandleSpace space) noexcept;
		// The world length one pixel covers at `point`.
		RAVEN_API float WorldPerPixel(const HandleView& view, Vec3 point) noexcept;
		RAVEN_API std::vector<HandleShape> Build(EditorTool tool, const HandleFrame& frame, const HandleView& view);
		// The part under a pixel of the view rectangle, or None.
		RAVEN_API HandlePart HitTest(EditorTool tool, const HandleFrame& frame, const HandleView& view, ViewPoint cursor);
		// The entity's new transform after `change`. Its position moves, turns and (when all three factors are equal)
		// scales about the frame's origin; its rotation turns by the change in its parent's space; its scale is
		// multiplied. Empty when its parent's placement cannot be inverted or the result is not finite.
		RAVEN_API std::optional<ECS::TransformComponent> Apply(const HandleChange& change, const HandleFrame& frame,
			const HandleTarget& target) noexcept;
	}

	// One drag of a handle part, from the pixel it was pressed on.
	class HandleDrag
	{
	public:
		RAVEN_API HandleDrag(EditorTool tool, HandlePart part, const HandleFrame& frame, const HandleView& view,
			ViewPoint start);

		// The change with the cursor at `cursor`, snapped by `snap`. Empty when the cursor gives no answer (an axis
		// seen end-on, a plane edge-on): the last change stands.
		RAVEN_API std::optional<HandleChange> Follow(const HandleView& view, ViewPoint cursor, const HandleSnap& snap);

		EditorTool GetTool() const noexcept { return m_Tool; }
		HandlePart GetPart() const noexcept { return m_Part; }
		const HandleFrame& GetFrame() const noexcept { return m_Frame; }
		// The unsnapped angle turned so far, in radians, counting whole turns.
		float GetAngle() const noexcept { return m_Angle; }

	private:
		EditorTool m_Tool;
		HandlePart m_Part;
		HandleFrame m_Frame;
		ViewPoint m_Start;
		bool m_Valid = false;
		// Moving along an axis: where the press's ray met it.
		float m_StartAlong = 0.0f;
		// Moving on a plane or turning on one: where the press's ray met it.
		Vec3 m_StartPoint{};
		// Turning a ring seen edge-on, and scaling: the cursor's motion along a direction on the screen.
		bool m_ScreenTurn = false;
		double m_ScreenX = 0.0;
		double m_ScreenY = 0.0;
		double m_ScreenLength = 1.0;
		float m_Angle = 0.0f;
	};
}
