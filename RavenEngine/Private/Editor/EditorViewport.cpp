#include "Editor/EditorViewport.hpp"

#include "Core/GameSession.hpp"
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

		// A selection press starts a gesture where the button went down; it follows the cursor until release.
		const bool toggle = router.WasEnginePressed(EditorInput::Context, SelectToggle);
		if (toggle || router.WasEnginePressed(EditorInput::Context, Select))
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
			m_Gesture = gesture;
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
			m_Gesture->Finished = !down(Select) && !down(SelectToggle);
		}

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
		std::uint32_t framebufferHeight, std::uint32_t drawableWidth, std::uint32_t drawableHeight, GameSession& session)
	{
		m_Rendered = rendered;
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
		const Vec4 clip = rendered.Camera.Projection * (rendered.Camera.View * Vec4{ point.X, point.Y, point.Z, 1.0f });
		if (!(clip.W > 0.0f))
			return std::nullopt;
		// The inverse of ScreenPointToRay's pixel to clip mapping.
		return ViewPoint{ (clip.X / clip.W + 1.0) * 0.5 * rendered.Width, (clip.Y / clip.W + 1.0) * 0.5 * rendered.Height };
	}

	void EditorViewport::Click(const Gesture& gesture, const VulkanContext::RenderedCameraView& rendered, GameSession& session)
	{
		auto& scene = session.GetScene();
		const auto ray = ScreenPointToRay(rendered.Camera, rendered.Width, rendered.Height, gesture.StartX, gesture.StartY);
		if (!ray)
			return;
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
				if (!pixel || std::hypot(pixel->X - gesture.StartX, pixel->Y - gesture.StartY) > MarkerPickPixels)
					return true;
				const float distance = Dot(position - ray->Origin, ray->Direction);
				if (distance >= 0.0f && distance < nearest)
				{
					nearest = distance;
					hit = entity;
				}
				return true;
			});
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
}
