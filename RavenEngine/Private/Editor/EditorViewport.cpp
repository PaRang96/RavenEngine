#include "Editor/EditorViewport.hpp"

#include "Core/GameSession.hpp"
#include "Editor/EditorSession.hpp"
#include "Input/Shortcuts.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Platform/Input.hpp"
#include "Raven/Renderer/RenderWorld.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneAccess.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		using namespace EditorViewInput;

		// Navigation (docs/EditorDesign.md, 7a): the right button looks and flies with WASD, E and Q; Alt with the left
		// button orbits; the middle button pans. The left button selects, and with the shortcut modifier adds or removes.
		constexpr InputBinding LookKeys[]{ { InputCode::FromMouse(MouseButton::Right) } };
		constexpr InputBinding OrbitKeys[]{ { InputCode::FromMouse(MouseButton::Left), Modifier::Alt } };
		constexpr InputBinding PanKeys[]{ { InputCode::FromMouse(MouseButton::Middle) } };
		constexpr InputBinding SelectKeys[]{ { InputCode::FromMouse(MouseButton::Left) } };
		constexpr InputBinding SelectToggleKeys[]{ { InputCode::FromMouse(MouseButton::Left), ShortcutModifier } };
		constexpr InputBinding ForwardKeys[]{ { InputCode::FromKey(Key::W) } };
		constexpr InputBinding BackKeys[]{ { InputCode::FromKey(Key::S) } };
		constexpr InputBinding LeftKeys[]{ { InputCode::FromKey(Key::A) } };
		constexpr InputBinding RightKeys[]{ { InputCode::FromKey(Key::D) } };
		constexpr InputBinding UpKeys[]{ { InputCode::FromKey(Key::E) } };
		constexpr InputBinding DownKeys[]{ { InputCode::FromKey(Key::Q) } };
		constexpr EngineAction Actions[]{
			{ Look, LookKeys },
			{ Orbit, OrbitKeys },
			{ Pan, PanKeys },
			{ Select, SelectKeys },
			{ SelectToggle, SelectToggleKeys },
			{ FlyForward, ForwardKeys },
			{ FlyBack, BackKeys },
			{ FlyLeft, LeftKeys },
			{ FlyRight, RightKeys },
			{ FlyUp, UpKeys },
			{ FlyDown, DownKeys },
		};

		// Debug-line colours, 0xAABBGGRR in linear values.
		constexpr std::uint32_t GridMinor = 0xff303030u;
		constexpr std::uint32_t GridMajor = 0xff505050u;
		constexpr std::uint32_t AxisX = 0xff2020b0u;
		constexpr std::uint32_t AxisY = 0xff20b020u;
		constexpr std::uint32_t AxisZ = 0xffb02020u;
		constexpr std::uint32_t Marker = 0xffc0c0c0u;
		constexpr std::uint32_t MarkerSelected = 0xff0060ffu;
		constexpr std::uint32_t MarkerLocked = 0xff505050u;
		constexpr std::uint32_t Box = 0xffffffffu;
		// The handles' axes, the middle of the scale handle, and the part under the cursor or being dragged.
		constexpr std::uint32_t HandleX = 0xff1818e0u;
		constexpr std::uint32_t HandleY = 0xff18c018u;
		constexpr std::uint32_t HandleZ = 0xffe03818u;
		constexpr std::uint32_t HandleCenter = 0xffd0d0d0u;
		constexpr std::uint32_t HandleActive = 0xff00e0ffu;
		// The grid: one line a metre, a brighter one every ten, out to this many metres around the pivot.
		constexpr int GridReach = 50;
		// A marker's arms, in pixels on the screen.
		constexpr float MarkerPixels = 8.0f;

		bool Contains(std::span<const ECS::EntityRef> list, ECS::EntityRef entity) noexcept
		{
			return std::find(list.begin(), list.end(), entity) != list.end();
		}

		Vec3 PositionOf(const Mat4& world) noexcept
		{
			return { world(0, 3), world(1, 3), world(2, 3) };
		}

		void AddLine(std::vector<DebugLineVertex>& lines, Vec3 from, Vec3 to, std::uint32_t color)
		{
			lines.push_back({ from, color });
			lines.push_back({ to, color });
		}

		std::uint32_t HandleColor(HandlePart part) noexcept
		{
			switch (part)
			{
			case HandlePart::AxisX: case HandlePart::PlaneX: return HandleX;
			case HandlePart::AxisY: case HandlePart::PlaneY: return HandleY;
			case HandlePart::AxisZ: case HandlePart::PlaneZ: return HandleZ;
			default: return HandleCenter;
			}
		}

		// A quarter as bright (in linear values), for the far half of a ring.
		std::uint32_t Dimmed(std::uint32_t color) noexcept
		{
			return (color & 0xff000000u) | ((color >> 2) & 0x003f3f3fu);
		}

		bool SameChange(const HandleChange& left, const HandleChange& right) noexcept
		{
			const auto same = [](Vec3 a, Vec3 b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; };
			return same(left.Move, right.Move) && same(left.Scale, right.Scale) && left.Rotate.X == right.Rotate.X &&
				left.Rotate.Y == right.Rotate.Y && left.Rotate.Z == right.Rotate.Z && left.Rotate.W == right.Rotate.W;
		}

		// A point a little beyond the near plane under a pixel of the view rectangle, so lines drawn there lie over the scene.
		std::optional<Vec3> NearPoint(const VulkanContext::RenderedCameraView& rendered, double x, double y)
		{
			const auto ray = ScreenPointToRay(rendered.Camera, rendered.Width, rendered.Height,
				std::clamp(x, 0.0, rendered.Width - 0.001), std::clamp(y, 0.0, rendered.Height - 0.001));
			if (!ray)
				return std::nullopt;
			return ray->Origin + ray->Direction * (EditorCamera::NearPlane * 0.5f);
		}
	}

	std::span<const EngineAction> EditorViewport::GetActions() noexcept
	{
		return Actions;
	}

	ECS::OutlineComponent EditorViewport::GetSelectionOutline() noexcept
	{
		ECS::OutlineComponent outline;
		outline.Color = { 1.0f, 0.55f, 0.1f, 1.0f };
		outline.WidthPixels = 2.0f;
		outline.Visibility = ECS::OutlineVisibility::Visible;
		return outline;
	}

	bool EditorViewport::IsHidden(ECS::EntityRef entity) const noexcept
	{
		return Contains(m_Hidden, entity);
	}

	bool EditorViewport::IsLocked(ECS::EntityRef entity) const noexcept
	{
		return Contains(m_Locked, entity);
	}

	bool EditorViewport::IsSelectable(Scene& scene, ECS::Entity entity) const noexcept
	{
		const auto id = scene.GetRef(entity);
		return !id.IsNull() && !IsHidden(id) && !IsLocked(id);
	}

	void EditorViewport::Update(const InputRouter& router, const InputState& input, float seconds, GameSession& session,
		RenderWorld& world)
	{
		auto& scene = session.GetScene();
		// The first editing frame starts where the scene's camera stands.
		if (!m_Placed)
		{
			m_Placed = true;
			const auto camera = session.GetSceneCamera();
			if (!camera.IsNull())
			{
				const auto placed = scene.GetWorldTransform(camera);
				m_Camera.PlaceAt(PositionOf(placed), { placed(0, 1), placed(1, 1), placed(2, 1) });
			}
			else
				m_Camera.PlaceAt({ 0.0f, -10.0f, 5.0f }, { 0.0f, 2.0f, -1.0f });
			m_Builder = [this](std::uint32_t width, std::uint32_t height) -> std::optional<CameraView>
			{
				return m_Camera.TakeView(static_cast<float>(width) / static_cast<float>(std::max(height, 1u)));
			};
		}

		const auto down = [&](std::string_view action) { return router.IsEngineDown(EditorInput::Context, action); };
		const auto axis = [&](std::string_view positive, std::string_view negative)
		{
			return (down(positive) ? 1.0f : 0.0f) - (down(negative) ? 1.0f : 0.0f);
		};
		EditorCameraInput navigation;
		navigation.Look = down(Look);
		navigation.Orbit = down(Orbit);
		navigation.Pan = down(Pan);
		navigation.CursorX = static_cast<float>(input.CursorDeltaX);
		navigation.CursorY = static_cast<float>(input.CursorDeltaY);
		navigation.Wheel = input.ScrollY;
		navigation.Fly = { axis(FlyRight, FlyLeft), axis(FlyForward, FlyBack), axis(FlyUp, FlyDown) };
		navigation.Seconds = seconds;
		navigation.ViewHeight = m_Rendered ? m_Rendered->Height : 1u;
		const float speed = m_Camera.GetFlySpeed();
		m_Camera.Navigate(navigation);
		if (m_Camera.GetFlySpeed() != speed)
			Log(LogLevel::Info, std::format("Fly speed: {:.2f} m/s", m_Camera.GetFlySpeed()));

		// A drag follows the cursor until release. It is over when its step closed under it (an undo, Play).
		auto& history = m_Editor.GetHistory();
		if (m_Drag && !history.IsOpen())
			m_Drag.reset();
		const bool held = down(Select) || down(SelectToggle);
		if (m_Drag)
		{
			FollowDrag(input, session);
			if (m_Drag && !held)
				FinishDrag();
		}

		// A press on the handle drags it (the shortcut modifier inverts snapping); any other press starts a selection
		// gesture where the button went down, which follows the cursor until release.
		const bool toggle = router.WasEnginePressed(EditorInput::Context, SelectToggle);
		if (!m_Drag && (toggle || router.WasEnginePressed(EditorInput::Context, Select)))
		{
			Gesture gesture;
			gesture.Toggle = toggle;
			gesture.StartX = gesture.EndX = input.CursorX;
			gesture.StartY = gesture.EndY = input.CursorY;
			for (const auto& event : input.Events)
				if (event.Code == InputCode::FromMouse(MouseButton::Left) && event.Transition == InputTransition::Pressed)
				{
					gesture.StartX = gesture.EndX = event.X;
					gesture.StartY = gesture.EndY = event.Y;
				}
			const auto press = ToView(gesture.StartX, gesture.StartY);
			const auto frame = m_Rendered && m_Tool != EditorTool::Select ? GetHandleFrame(scene) : std::nullopt;
			const auto part = frame ? EditorHandles::HitTest(m_Tool, *frame, GetHandleView(), press) : HandlePart::None;
			if (part != HandlePart::None)
				StartHandleDrag(part, press, scene);
			else
			{
				// A plain press on a selected entity that can move may become a drag over the surfaces.
				if (!toggle && m_Rendered)
					if (const auto hit = HitAt(press, *m_Rendered, session); !hit.IsNull())
						if (const auto id = scene.GetRef(hit); Contains(m_Selection, id) && !IsLocked(id))
							gesture.Body = id;
				m_Gesture = gesture;
			}
		}
		if (m_Gesture && !m_Gesture->Finished)
		{
			if (input.HasCursorPosition)
			{
				m_Gesture->EndX = input.CursorX;
				m_Gesture->EndY = input.CursorY;
			}
			m_Gesture->Box = m_Gesture->Box || std::hypot(m_Gesture->EndX - m_Gesture->StartX,
				m_Gesture->EndY - m_Gesture->StartY) > DragPixels;
			m_Gesture->Finished = !held;
			if (m_Gesture->Box && !m_Gesture->Finished && !m_Gesture->Body.IsNull())
			{
				const auto body = m_Gesture->Body;
				m_Gesture.reset();
				StartSurfaceDrag(body, scene, session);
				FollowDrag(input, session);
			}
		}

		// The handle part under the cursor, or the one being dragged, is drawn highlighted.
		m_Hover = HandlePart::None;
		if (m_Drag && m_Drag->Handle)
			m_Hover = m_Drag->Handle->GetPart();
		else if (!m_Drag && !m_Gesture && m_Rendered && m_Tool != EditorTool::Select && input.HasCursorPosition &&
			!navigation.Look && !navigation.Orbit && !navigation.Pan)
			if (const auto frame = GetHandleFrame(scene))
				m_Hover = EditorHandles::HitTest(m_Tool, *frame, GetHandleView(), ToView(input.CursorX, input.CursorY));

		// The render world draws the selection's outline and leaves out hidden entities; it hears only of changes.
		std::vector<ECS::Entity> selected;
		std::vector<ECS::Entity> hidden;
		for (const auto id : m_Selection)
			if (const auto entity = scene.Resolve(id); !entity.IsNull())
				selected.push_back(entity);
		for (const auto id : m_Hidden)
			if (const auto entity = scene.Resolve(id); !entity.IsNull())
				hidden.push_back(entity);
		if (&world != m_MarkedWorld || selected != m_MarkedSelection || hidden != m_MarkedHidden)
		{
			world.SetEditorMarks(selected, hidden, GetSelectionOutline());
			m_MarkedWorld = &world;
			m_MarkedSelection = std::move(selected);
			m_MarkedHidden = std::move(hidden);
		}
	}

	ViewPoint EditorViewport::ToView(double x, double y) const noexcept
	{
		const auto originX = m_Rendered ? m_Rendered->X : 0u;
		const auto originY = m_Rendered ? m_Rendered->Y : 0u;
		return { (std::floor(x) + 0.5) * m_ScaleX - originX, (std::floor(y) + 0.5) * m_ScaleY - originY };
	}

	void EditorViewport::AfterRender(const VulkanContext::RenderedCameraView& rendered, std::uint32_t framebufferWidth,
		std::uint32_t framebufferHeight, std::uint32_t drawableWidth, std::uint32_t drawableHeight, float contentScale,
		GameSession& session)
	{
		m_Rendered = rendered;
		m_ContentScale = contentScale > 0.0f && std::isfinite(contentScale) ? contentScale : 1.0f;
		if (framebufferWidth != 0 && framebufferHeight != 0)
		{
			m_ScaleX = static_cast<double>(drawableWidth) / framebufferWidth;
			m_ScaleY = static_cast<double>(drawableHeight) / framebufferHeight;
		}
		if (!m_Gesture || !m_Gesture->Finished)
			return;
		const auto gesture = *m_Gesture;
		m_Gesture.reset();
		// A press outside the view rectangle selects nothing; a box may end anywhere.
		const auto start = FramebufferPointToView(gesture.StartX, gesture.StartY, framebufferWidth, framebufferHeight,
			drawableWidth, drawableHeight, rendered.GetRect());
		if (!start)
			return;
		const auto end = ToView(gesture.EndX, gesture.EndY);
		Gesture local = gesture;
		local.StartX = start->X;
		local.StartY = start->Y;
		local.EndX = end.X;
		local.EndY = end.Y;
		if (gesture.Box)
			SelectBox(local, rendered, session.GetScene());
		else
			Click(local, rendered, session);
	}

	std::optional<ViewPoint> EditorViewport::Project(const VulkanContext::RenderedCameraView& rendered, Vec3 point) noexcept
	{
		return WorldPointToScreen(rendered.Camera, rendered.Width, rendered.Height, point);
	}

	ECS::Entity EditorViewport::HitAt(ViewPoint point, const VulkanContext::RenderedCameraView& rendered,
		GameSession& session) const
	{
		auto& scene = session.GetScene();
		const auto ray = ScreenPointToRay(rendered.Camera, rendered.Width, rendered.Height, point.X, point.Y);
		if (!ray)
			return {};
		const float reach = RayDistanceToFarPlane(rendered.Camera, *ray, EditorCamera::FarPlane).value_or(EditorCamera::FarPlane);
		// The nearest of the mesh under the cursor and the markers of entities without a mesh near it.
		ECS::Entity hit;
		float nearest = std::numeric_limits<float>::max();
		if (const auto picked = session.Pick(*ray, reach, [&](ECS::Entity entity) { return !IsSelectable(scene, entity); }))
		{
			hit = picked->Entity;
			nearest = picked->Distance;
		}
		scene.GetAccess().View<const ECS::WorldTransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::WorldTransformComponent& placed)
			{
				if (scene.FindComponent<ECS::StaticMeshComponent>(entity) || !IsSelectable(scene, entity))
					return true;
				const Vec3 position = PositionOf(placed.World);
				const auto pixel = Project(rendered, position);
				if (!pixel || std::hypot(pixel->X - point.X, pixel->Y - point.Y) > MarkerPickPixels)
					return true;
				const float distance = Dot(position - ray->Origin, ray->Direction);
				if (distance >= 0.0f && distance < nearest)
				{
					nearest = distance;
					hit = entity;
				}
				return true;
			});
		return hit;
	}

	void EditorViewport::Click(const Gesture& gesture, const VulkanContext::RenderedCameraView& rendered, GameSession& session)
	{
		auto& scene = session.GetScene();
		const auto hit = HitAt({ gesture.StartX, gesture.StartY }, rendered, session);
		const auto id = hit.IsNull() ? ECS::EntityRef{} : scene.GetRef(hit);
		if (gesture.Toggle)
		{
			if (id.IsNull())
				return;
			if (const auto found = std::find(m_Selection.begin(), m_Selection.end(), id); found != m_Selection.end())
				m_Selection.erase(found);
			else
				m_Selection.push_back(id);
		}
		else
		{
			m_Selection.clear();
			if (!id.IsNull())
				m_Selection.push_back(id);
		}
		ReportSelection(scene);
	}

	void EditorViewport::SelectBox(const Gesture& gesture, const VulkanContext::RenderedCameraView& rendered, Scene& scene)
	{
		const double left = std::min(gesture.StartX, gesture.EndX);
		const double right = std::max(gesture.StartX, gesture.EndX);
		const double top = std::min(gesture.StartY, gesture.EndY);
		const double bottom = std::max(gesture.StartY, gesture.EndY);
		// A plain box replaces the selection; with the shortcut modifier it adds to it.
		if (!gesture.Toggle)
			m_Selection.clear();
		scene.GetAccess().View<const ECS::WorldTransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::WorldTransformComponent& placed)
			{
				if (!IsSelectable(scene, entity))
					return true;
				const auto pixel = Project(rendered, PositionOf(placed.World));
				const auto id = scene.GetRef(entity);
				if (pixel && pixel->X >= left && pixel->X <= right && pixel->Y >= top && pixel->Y <= bottom &&
					!Contains(m_Selection, id))
					m_Selection.push_back(id);
				return true;
			});
		ReportSelection(scene);
	}

	void EditorViewport::ReportSelection(Scene& scene) const
	{
		std::string names;
		std::size_t shown = 0;
		for (const auto id : m_Selection)
		{
			const auto entity = scene.Resolve(id);
			if (entity.IsNull() || ++shown > 5)
				continue;
			names += (names.empty() ? "" : ", ") + scene.GetLabel(entity);
		}
		if (shown > 5)
			names += std::format(" and {} more", shown - 5);
		Log(LogLevel::Info, m_Selection.empty() ? std::string("Selected nothing") :
			std::format("Selected {}: {}", m_Selection.size(), names));
	}

	void EditorViewport::AddDebugLines(std::vector<DebugLineVertex>& lines, Scene& scene) const
	{
		const auto mode = m_Camera.GetMode();
		if (m_Grid)
		{
			// The grid lies in the ground plane, or in the plane an orthographic side view faces; it is centred on the
			// pivot, snapped to whole metres.
			const Vec3 pivot = m_Camera.GetPivot();
			const auto snap = [](float value) { return std::isfinite(value) ? std::round(value) : 0.0f; };
			// The plane's two axes, and the colour of the lines along each when they cross the origin.
			Vec3 across{ 1.0f, 0.0f, 0.0f };
			Vec3 along{ 0.0f, 1.0f, 0.0f };
			std::uint32_t acrossAxis = AxisX;
			std::uint32_t alongAxis = AxisY;
			if (mode == EditorViewMode::Front)
			{
				along = { 0.0f, 0.0f, 1.0f };
				alongAxis = AxisZ;
			}
			else if (mode == EditorViewMode::Side)
			{
				across = { 0.0f, 1.0f, 0.0f };
				along = { 0.0f, 0.0f, 1.0f };
				acrossAxis = AxisY;
				alongAxis = AxisZ;
			}
			const float centerAcross = snap(Dot(pivot, across));
			const float centerAlong = snap(Dot(pivot, along));
			const auto reach = static_cast<float>(GridReach);
			for (int step = -GridReach; step <= GridReach; ++step)
			{
				const float a = centerAcross + static_cast<float>(step);
				const float b = centerAlong + static_cast<float>(step);
				const auto color = [](float at, std::uint32_t axis)
				{
					return at == 0.0f ? axis : std::fmod(std::abs(at), 10.0f) == 0.0f ? GridMajor : GridMinor;
				};
				AddLine(lines, across * a + along * (centerAlong - reach), across * a + along * (centerAlong + reach),
					color(a, alongAxis));
				AddLine(lines, along * b + across * (centerAcross - reach), along * b + across * (centerAcross + reach),
					color(b, acrossAxis));
			}
		}

		// A marker on each visible entity without a mesh, sized to a few pixels where it stands.
		const Vec3 eye = m_Camera.GetEye();
		const Vec3 forward = m_Camera.GetForward();
		const float height = m_Rendered ? static_cast<float>(m_Rendered->Height) : 1.0f;
		scene.GetAccess().View<const ECS::WorldTransformComponent>().Each(
			[&](ECS::Entity entity, const ECS::WorldTransformComponent& placed)
			{
				const auto id = scene.GetRef(entity);
				if (scene.FindComponent<ECS::StaticMeshComponent>(entity) || IsHidden(id))
					return true;
				const Vec3 position = PositionOf(placed.World);
				const float depth = mode == EditorViewMode::Perspective ? std::max(Dot(position - eye, forward), 0.0f) : 0.0f;
				const float worldHeight = mode == EditorViewMode::Perspective ?
					2.0f * depth * std::tan(EditorCamera::VerticalFov * 0.5f) : 0.0f;
				// Orthographic views show the same size everywhere: read it from the projection's scale.
				const float viewHeight = mode == EditorViewMode::Perspective || !m_Rendered ? worldHeight :
					2.0f / std::abs(m_Rendered->Camera.Projection(1, 1));
				const float arm = viewHeight / height * MarkerPixels;
				if (!(arm > 0.0f) || !std::isfinite(arm))
					return true;
				const auto color = Contains(m_Selection, id) ? MarkerSelected : IsLocked(id) ? MarkerLocked : Marker;
				AddLine(lines, position - Vec3{ arm, 0.0f, 0.0f }, position + Vec3{ arm, 0.0f, 0.0f }, color);
				AddLine(lines, position - Vec3{ 0.0f, arm, 0.0f }, position + Vec3{ 0.0f, arm, 0.0f }, color);
				AddLine(lines, position - Vec3{ 0.0f, 0.0f, arm }, position + Vec3{ 0.0f, 0.0f, arm }, color);
				return true;
			});

		// The selection box, while dragging, just beyond the near plane of the last frame's camera.
		if (m_Gesture && m_Gesture->Box && m_Rendered)
		{
			const auto& rendered = *m_Rendered;
			const auto start = ToView(m_Gesture->StartX, m_Gesture->StartY);
			const auto end = ToView(m_Gesture->EndX, m_Gesture->EndY);
			const auto a = NearPoint(rendered, start.X, start.Y);
			const auto b = NearPoint(rendered, end.X, start.Y);
			const auto c = NearPoint(rendered, end.X, end.Y);
			const auto d = NearPoint(rendered, start.X, end.Y);
			if (a && b && c && d)
			{
				AddLine(lines, *a, *b, Box);
				AddLine(lines, *b, *c, Box);
				AddLine(lines, *c, *d, Box);
				AddLine(lines, *d, *a, Box);
			}
		}
		AddHandleLines(lines, scene);
	}

	void EditorViewport::FrameSelection(GameSession& session)
	{
		auto& scene = session.GetScene();
		Vec3 minimum{ std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max() };
		Vec3 maximum = minimum * -1.0f;
		bool any = false;
		const auto include = [&](Vec3 low, Vec3 high)
		{
			minimum = { std::min(minimum.X, low.X), std::min(minimum.Y, low.Y), std::min(minimum.Z, low.Z) };
			maximum = { std::max(maximum.X, high.X), std::max(maximum.Y, high.Y), std::max(maximum.Z, high.Z) };
			any = true;
		};
		for (const auto id : m_Selection)
		{
			const auto entity = scene.Resolve(id);
			if (entity.IsNull())
				continue;
			if (const auto bounds = session.GetMeshBounds(entity))
				include(bounds->first, bounds->second);
			else
			{
				const Vec3 position = PositionOf(scene.GetWorldTransform(entity));
				include(position, position);
			}
		}
		if (!any)
		{
			Log(LogLevel::Info, "Frame: nothing is selected");
			return;
		}
		m_Camera.Frame(minimum, maximum);
	}

	void EditorViewport::ClearSelection()
	{
		if (m_Drag)
		{
			CancelDrag();
			return;
		}
		m_Selection.clear();
		Log(LogLevel::Info, "Selected nothing");
	}

	void EditorViewport::HideSelection()
	{
		// Hidden entities leave the selection: what cannot be seen is not edited by mistake.
		for (const auto id : m_Selection)
			if (!IsHidden(id))
				m_Hidden.push_back(id);
		Log(LogLevel::Info, std::format("Hid {}; {} hidden", m_Selection.size(), m_Hidden.size()));
		m_Selection.clear();
	}

	void EditorViewport::UnhideAll()
	{
		Log(LogLevel::Info, std::format("Showed {} hidden", m_Hidden.size()));
		m_Hidden.clear();
	}

	void EditorViewport::LockSelection()
	{
		for (const auto id : m_Selection)
			if (!IsLocked(id))
				m_Locked.push_back(id);
		Log(LogLevel::Info, std::format("Locked {}; {} locked", m_Selection.size(), m_Locked.size()));
	}

	void EditorViewport::UnlockAll()
	{
		Log(LogLevel::Info, std::format("Unlocked {}", m_Locked.size()));
		m_Locked.clear();
	}

	void EditorViewport::SetViewMode(EditorViewMode mode)
	{
		m_Camera.SetMode(mode);
		constexpr const char* Names[]{ "Perspective", "Top", "Front", "Side" };
		Log(LogLevel::Info, std::format("View: {}", Names[static_cast<std::size_t>(mode)]));
	}

	void EditorViewport::ToggleGrid()
	{
		m_Grid = !m_Grid;
		Log(LogLevel::Info, m_Grid ? "Grid on" : "Grid off");
	}

	void EditorViewport::SetTool(EditorTool tool)
	{
		if (m_Drag)
			return;
		m_Tool = tool;
		constexpr const char* Names[]{ "Select", "Move", "Rotate", "Scale" };
		Log(LogLevel::Info, std::format("Tool: {}", Names[static_cast<std::size_t>(tool)]));
	}

	void EditorViewport::ToggleHandleSpace()
	{
		if (m_Drag)
			return;
		m_Space = m_Space == HandleSpace::World ? HandleSpace::Local : HandleSpace::World;
		Log(LogLevel::Info, m_Space == HandleSpace::World ? "Handle axes: world" : "Handle axes: local");
	}

	std::optional<HandleFrame> EditorViewport::GetHandleFrame(Scene& scene) const
	{
		for (auto id = m_Selection.rbegin(); id != m_Selection.rend(); ++id)
		{
			const auto entity = scene.Resolve(*id);
			if (entity.IsNull() || IsLocked(*id) || !scene.FindComponent<ECS::TransformComponent>(entity))
				continue;
			// Scaling follows the entity's own axes, which its scale is along.
			return EditorHandles::MakeFrame(scene.GetWorldTransform(entity),
				m_Tool == EditorTool::Scale ? HandleSpace::Local : m_Space);
		}
		return std::nullopt;
	}

	std::vector<EditorViewport::DragTarget> EditorViewport::GetDragTargets(Scene& scene) const
	{
		const auto movable = [&](ECS::EntityRef id, ECS::Entity entity)
		{
			return !entity.IsNull() && !IsLocked(id) && scene.FindComponent<ECS::TransformComponent>(entity);
		};
		std::vector<DragTarget> targets;
		for (const auto id : m_Selection)
		{
			const auto entity = scene.Resolve(id);
			if (!movable(id, entity))
				continue;
			// A selected ancestor moves this one already.
			bool nested = false;
			for (auto parent = scene.GetParent(entity); !parent.IsNull() && !nested; parent = scene.GetParent(parent))
			{
				const auto parentId = scene.GetRef(parent);
				nested = Contains(m_Selection, parentId) && movable(parentId, parent);
			}
			if (nested)
				continue;
			const auto parent = scene.GetParent(entity);
			targets.push_back({ id, { *scene.FindComponent<ECS::TransformComponent>(entity), scene.GetWorldTransform(entity),
				parent.IsNull() ? Mat4::Identity() : scene.GetWorldTransform(parent) } });
		}
		return targets;
	}

	HandleView EditorViewport::GetHandleView() const
	{
		HandleView view;
		if (m_Rendered)
		{
			view.Camera = m_Rendered->Camera;
			view.Width = m_Rendered->Width;
			view.Height = m_Rendered->Height;
		}
		view.PixelScale = m_ContentScale;
		return view;
	}

	HandleSnap EditorViewport::GetSnap(const InputState& input) const
	{
		// The game's steps; the shortcut modifier held turns them off, or, where a step is off, on at its default.
		const auto& settings = m_Editor.GetGameSettings();
		const EditorGameSettings defaults;
		const bool invert = (input.GetModifiers() & ShortcutModifier) != Modifier::None;
		const auto step = [invert](float value, float fallback)
		{
			const float set = value > 0.0f && std::isfinite(value) ? value : 0.0f;
			return invert ? (set > 0.0f ? 0.0f : fallback) : set;
		};
		return { step(settings.MoveSnap, defaults.MoveSnap),
			step(settings.RotateSnapDegrees, defaults.RotateSnapDegrees) * std::numbers::pi_v<float> / 180.0f,
			step(settings.ScaleSnap, defaults.ScaleSnap) };
	}

	void EditorViewport::StartHandleDrag(HandlePart part, ViewPoint start, Scene& scene)
	{
		auto& history = m_Editor.GetHistory();
		auto targets = GetDragTargets(scene);
		const auto frame = GetHandleFrame(scene);
		if (targets.empty() || !frame || history.IsOpen())
			return;
		Drag drag;
		drag.Handle.emplace(m_Tool, part, *frame, GetHandleView(), start);
		drag.Frame = *frame;
		drag.Targets = std::move(targets);
		drag.Name = drag.Targets.size() == 1 ? scene.GetLabel(scene.Resolve(drag.Targets.front().Id)) :
			std::format("{} entities", drag.Targets.size());
		const char* key = m_Tool == EditorTool::Move ? "Move {0}" : m_Tool == EditorTool::Rotate ? "Rotate {0}" : "Scale {0}";
		history.Begin({ key, { drag.Name } });
		m_Drag = std::move(drag);
	}

	void EditorViewport::StartSurfaceDrag(ECS::EntityRef body, Scene& scene, GameSession& session)
	{
		auto& history = m_Editor.GetHistory();
		auto targets = GetDragTargets(scene);
		const auto entity = scene.Resolve(body);
		if (targets.empty() || entity.IsNull() || history.IsOpen())
			return;
		Drag drag;
		drag.Primary = body;
		drag.PrimaryStart = PositionOf(scene.GetWorldTransform(entity));
		drag.Frame.Origin = drag.PrimaryStart;
		if (const auto bounds = session.GetMeshBounds(entity))
		{
			drag.BoundsLow = bounds->first - drag.PrimaryStart;
			drag.BoundsHigh = bounds->second - drag.PrimaryStart;
		}
		drag.Targets = std::move(targets);
		drag.Name = drag.Targets.size() == 1 ? scene.GetLabel(entity) : std::format("{} entities", drag.Targets.size());
		history.Begin({ "Move {0}", { drag.Name } });
		m_Drag = std::move(drag);
	}

	void EditorViewport::FollowDrag(const InputState& input, GameSession& session)
	{
		if (!m_Drag || !m_Rendered || !input.HasCursorPosition)
			return;
		auto& scene = session.GetScene();
		const auto cursor = ToView(input.CursorX, input.CursorY);
		std::optional<HandleChange> change;
		if (m_Drag->Handle)
			change = m_Drag->Handle->Follow(GetHandleView(), cursor, GetSnap(input));
		else
		{
			// Over the surface under the cursor, passing through the dragged entities and their children; over the
			// level the entity started at where there is none.
			const auto& rendered = *m_Rendered;
			const auto ray = ScreenPointToRay(rendered.Camera, rendered.Width, rendered.Height,
				std::clamp(cursor.X, 0.0, rendered.Width - 0.001), std::clamp(cursor.Y, 0.0, rendered.Height - 0.001));
			if (!ray)
				return;
			const auto dragged = [&](ECS::Entity entity)
			{
				if (IsHidden(scene.GetRef(entity)))
					return true;
				for (auto at = entity; !at.IsNull(); at = scene.GetParent(at))
				{
					const auto id = scene.GetRef(at);
					if (std::any_of(m_Drag->Targets.begin(), m_Drag->Targets.end(),
						[&](const DragTarget& target) { return target.Id == id; }))
						return true;
				}
				return false;
			};
			const float reach = RayDistanceToFarPlane(rendered.Camera, *ray, EditorCamera::FarPlane)
				.value_or(EditorCamera::FarPlane);
			Vec3 target;
			if (const auto hit = session.Pick(*ray, reach, dragged))
			{
				// The bounds' deepest corner against the surface rests on it.
				float lift = 0.0f;
				for (int corner = 0; corner < 8; ++corner)
				{
					const Vec3 offset{ (corner & 1) ? m_Drag->BoundsHigh.X : m_Drag->BoundsLow.X,
						(corner & 2) ? m_Drag->BoundsHigh.Y : m_Drag->BoundsLow.Y,
						(corner & 4) ? m_Drag->BoundsHigh.Z : m_Drag->BoundsLow.Z };
					lift = std::max(lift, -Dot(offset, hit->Normal));
				}
				target = ray->Origin + ray->Direction * hit->Distance + hit->Normal * lift;
			}
			else
			{
				const float across = ray->Direction.Z;
				const float distance = std::abs(across) > 1.0e-4f ? (m_Drag->PrimaryStart.Z - ray->Origin.Z) / across : -1.0f;
				if (!(distance > 0.0f) || distance > reach)
					return;
				target = ray->Origin + ray->Direction * distance;
			}
			change = HandleChange{};
			change->Move = target - m_Drag->PrimaryStart;
		}
		if (!change || (m_Drag->Applied && SameChange(*m_Drag->Applied, *change)))
			return;
		ApplyDrag(*change);
	}

	void EditorViewport::ApplyDrag(const HandleChange& change)
	{
		auto& history = m_Editor.GetHistory();
		try
		{
			for (const auto& target : m_Drag->Targets)
				if (const auto placed = EditorHandles::Apply(change, m_Drag->Frame, target.Start))
					history.Apply(EditCommand::Set<ECS::TransformComponent>(target.Id, *placed));
			m_Drag->Applied = change;
		}
		catch (const std::invalid_argument& error)
		{
			Log(LogLevel::Warning, std::format("The drag of {} stopped: {}", m_Drag->Name, error.what()));
			CancelDrag();
		}
	}

	void EditorViewport::FinishDrag()
	{
		auto drag = std::move(*m_Drag);
		m_Drag.reset();
		m_Editor.GetHistory().Commit();
		if (!drag.Applied)
			return;
		const auto& change = *drag.Applied;
		const auto tool = drag.Handle ? drag.Handle->GetTool() : EditorTool::Move;
		if (tool == EditorTool::Move)
			Log(LogLevel::Info, std::format("Moved {} by {:.2f}, {:.2f}, {:.2f} m", drag.Name, change.Move.X, change.Move.Y,
				change.Move.Z));
		else if (tool == EditorTool::Rotate)
		{
			const float sine = std::sqrt(change.Rotate.X * change.Rotate.X + change.Rotate.Y * change.Rotate.Y +
				change.Rotate.Z * change.Rotate.Z);
			Log(LogLevel::Info, std::format("Rotated {} by {:.1f} degrees", drag.Name,
				2.0f * std::atan2(sine, std::abs(change.Rotate.W)) * 180.0f / std::numbers::pi_v<float>));
		}
		else
			Log(LogLevel::Info, std::format("Scaled {} by {:.2f}, {:.2f}, {:.2f}", drag.Name, change.Scale.X, change.Scale.Y,
				change.Scale.Z));
	}

	void EditorViewport::CancelDrag()
	{
		m_Drag.reset();
		auto& history = m_Editor.GetHistory();
		if (history.IsOpen())
			history.Cancel();
		Log(LogLevel::Info, "Cancelled the drag");
	}

	void EditorViewport::AddHandleLines(std::vector<DebugLineVertex>& lines, Scene& scene) const
	{
		if (m_Tool == EditorTool::Select || !m_Rendered || m_Rendered->Height == 0)
			return;
		const auto frame = GetHandleFrame(scene);
		if (!frame)
			return;
		// Drawn with this frame's camera, just beyond its near plane: over everything, at the pixels the handle covers.
		HandleView view = GetHandleView();
		view.Camera = m_Camera.GetView(static_cast<float>(m_Rendered->Width) / static_cast<float>(m_Rendered->Height));
		const Vec3 eye = m_Camera.GetEye();
		const Vec3 forward = m_Camera.GetForward();
		const bool perspective = m_Camera.GetMode() == EditorViewMode::Perspective;
		constexpr float Depth = EditorCamera::NearPlane * 2.0f;
		const auto onTop = [&](Vec3 point) -> std::optional<Vec3>
		{
			const float depth = Dot(point - eye, forward);
			if (!(depth > EditorCamera::NearPlane) || !std::isfinite(depth))
				return std::nullopt;
			return perspective ? eye + (point - eye) * (Depth / depth) : point - forward * (depth - Depth);
		};
		const float pixel = EditorHandles::WorldPerPixel(view, eye + forward * Depth);
		for (const auto& shape : EditorHandles::Build(m_Tool, *frame, view))
		{
			const auto color = shape.Part == m_Hover ? HandleActive : HandleColor(shape.Part);
			// Lines three pixels wide, but the squares' outlines.
			const int width = shape.Filled ? 1 : 3;
			const std::size_t count = shape.Closed ? shape.Points.size() : shape.Points.size() - 1;
			for (std::size_t index = 0; index < count; ++index)
			{
				const Vec3 from = shape.Points[index];
				const Vec3 to = shape.Points[(index + 1) % shape.Points.size()];
				const auto a = onTop(from);
				const auto b = onTop(to);
				if (!a || !b)
					continue;
				// A ring's far half is dimmer.
				const bool far = m_Tool == EditorTool::Rotate && Dot((from + to) * 0.5f - frame->Origin, eye - frame->Origin) < 0.0f;
				const auto shade = far && shape.Part != m_Hover ? Dimmed(color) : color;
				const auto side = TryNormalize(Cross(*b - *a, forward));
				for (int offset = -(width / 2); offset <= width / 2; ++offset)
				{
					const Vec3 shift = side ? *side * (pixel * static_cast<float>(offset)) : Vec3{};
					AddLine(lines, *a + shift, *b + shift, shade);
				}
			}
		}
	}
}
