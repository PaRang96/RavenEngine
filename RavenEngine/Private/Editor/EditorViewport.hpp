#pragma once

#include "Editor/EditorCamera.hpp"
#include "Editor/EditorHandles.hpp"
#include "Input/InputRouter.hpp"
#include "Raven/Components/OutlineComponent.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Renderer/DebugLines.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	class EditorSession;
	class GameSession;
	class RenderWorld;
	class Scene;
	struct InputState;

	// The editor's actions in its input context that are no command: navigation and selection (docs/EditorDesign.md, 7a).
	namespace EditorViewInput
	{
		inline constexpr std::string_view Look = "Look";
		inline constexpr std::string_view Orbit = "Orbit";
		inline constexpr std::string_view Pan = "Pan";
		inline constexpr std::string_view Select = "Select";
		inline constexpr std::string_view SelectToggle = "SelectToggle";
		inline constexpr std::string_view FlyForward = "FlyForward";
		inline constexpr std::string_view FlyBack = "FlyBack";
		inline constexpr std::string_view FlyLeft = "FlyLeft";
		inline constexpr std::string_view FlyRight = "FlyRight";
		inline constexpr std::string_view FlyUp = "FlyUp";
		inline constexpr std::string_view FlyDown = "FlyDown";

		// The fly keys act only while the look button is held, when the editor's commands do not run, so they may share
		// keys with commands (W is the move tool and flies forward).
		constexpr bool IsFly(std::string_view action) noexcept
		{
			return action == FlyForward || action == FlyBack || action == FlyLeft || action == FlyRight ||
				action == FlyUp || action == FlyDown;
		}
	}

	// The scene view while editing (docs/EditorDesign.md, section 3.5): the editor's camera, the selection, hidden and
	// locked entities, the grid, and the tools. The view's own state is the editor's alone: selecting, hiding or locking
	// never changes the scene or its file, and none of it is undone. Entities are kept by ID (EntityRef), so they survive
	// undo and redo. The tools change the scene only through the edit history, one step per drag.
	class EditorViewport
	{
	public:
		explicit EditorViewport(EditorSession& editor) noexcept : m_Editor(editor) {}
		EditorViewport(const EditorViewport&) = delete;
		EditorViewport& operator=(const EditorViewport&) = delete;

		// The selection's outline on the screen.
		static ECS::OutlineComponent GetSelectionOutline() noexcept;
		// A press that moves less than this many pixels before release is a click; further, a box.
		static constexpr float DragPixels = 4.0f;
		// How near, in pixels, a click must fall to an entity without a mesh to select it.
		static constexpr float MarkerPickPixels = 10.0f;

		// The navigation and selection actions with their default keys, joined to the editor context's.
		static std::span<const EngineAction> GetActions() noexcept;

		// Each editing frame before the scene is drawn: moves the camera, follows a selection press or a drag, and passes
		// the marks to the edited world's render world. On the first frame the camera starts where the scene's camera is.
		// A press on a handle drags it; a press on a selected entity that moves on drags it over the surfaces under the
		// cursor; any other press selects.
		void Update(const InputRouter& router, const InputState& input, float seconds, GameSession& session,
			RenderWorld& world);
		// The camera for GameSession::Render.
		const VulkanContext::CameraViewBuilder& GetViewBuilder() const noexcept { return m_Builder; }
		// After the frame is presented: a finished click or box selects against the camera and view rectangle it was
		// drawn with.
		// Cursor positions are the framebuffer's pixels, and the view rectangle the drawable's; the content scale is the
		// drawable's pixels per point, which the handles' sizes follow.
		void AfterRender(const VulkanContext::RenderedCameraView& rendered, std::uint32_t framebufferWidth,
			std::uint32_t framebufferHeight, std::uint32_t drawableWidth, std::uint32_t drawableHeight, float contentScale,
			GameSession& session);
		// The grid, a marker on each entity without a mesh, the selection box, and the tool's handle over everything.
		void AddDebugLines(std::vector<DebugLineVertex>& lines, Scene& scene) const;

		// The viewport's commands (docs/EditorDesign.md, section 3.3).
		void FrameSelection(GameSession& session);
		// Esc: cancels a drag, or else selects nothing.
		void ClearSelection();
		void HideSelection();
		void UnhideAll();
		void LockSelection();
		void UnlockAll();
		void SetViewMode(EditorViewMode mode);
		void ToggleGrid();
		void SetTool(EditorTool tool);
		void ToggleHandleSpace();

		std::span<const ECS::EntityRef> GetSelection() const noexcept { return m_Selection; }
		bool IsHidden(ECS::EntityRef entity) const noexcept;
		bool IsLocked(ECS::EntityRef entity) const noexcept;
		EditorCamera& GetCamera() noexcept { return m_Camera; }
		EditorTool GetTool() const noexcept { return m_Tool; }
		HandleSpace GetHandleSpace() const noexcept { return m_Space; }
		bool IsDragging() const noexcept { return m_Drag.has_value(); }

	private:
		struct Gesture
		{
			double StartX = 0.0;
			double StartY = 0.0;
			double EndX = 0.0;
			double EndY = 0.0;
			bool Toggle = false;
			bool Box = false;
			bool Finished = false;
			// Pressed on this selected entity: moving on drags it over the surfaces under the cursor.
			ECS::EntityRef Body;
		};

		// An entity a drag changes.
		struct DragTarget
		{
			ECS::EntityRef Id;
			HandleTarget Start;
		};

		// A drag in progress: of a handle part, or of the selection over the surfaces under the cursor. Its edit step is
		// open in the history until release.
		struct Drag
		{
			std::optional<HandleDrag> Handle;
			HandleFrame Frame;
			std::vector<DragTarget> Targets;
			// The surface drag's entity under the cursor, where it started, and how far its bounds reach from its
			// position along each world direction, so it rests on a surface rather than in it.
			ECS::EntityRef Primary;
			Vec3 PrimaryStart{};
			Vec3 BoundsLow{};
			Vec3 BoundsHigh{};
			std::optional<HandleChange> Applied;
			std::string Name;
		};

		// Selectable: not hidden and not locked.
		bool IsSelectable(Scene& scene, ECS::Entity entity) const noexcept;
		void Click(const Gesture& gesture, const VulkanContext::RenderedCameraView& rendered, GameSession& session);
		void SelectBox(const Gesture& gesture, const VulkanContext::RenderedCameraView& rendered, Scene& scene);
		void ReportSelection(Scene& scene) const;
		// The entity a click at a pixel of the view rectangle selects: the nearest of the mesh under it and the markers
		// of entities without a mesh near it.
		ECS::Entity HitAt(ViewPoint point, const VulkanContext::RenderedCameraView& rendered, GameSession& session) const;
		// The handle's frame: at the active entity (the last selected that can move), with the tool's axes.
		std::optional<HandleFrame> GetHandleFrame(Scene& scene) const;
		// The selected entities a drag moves: not locked, with a transform, and without a selected ancestor.
		std::vector<DragTarget> GetDragTargets(Scene& scene) const;
		HandleView GetHandleView() const;
		HandleSnap GetSnap(const InputState& input) const;
		void StartHandleDrag(HandlePart part, ViewPoint start, Scene& scene);
		void StartSurfaceDrag(ECS::EntityRef body, Scene& scene, GameSession& session);
		void FollowDrag(const InputState& input, GameSession& session);
		void ApplyDrag(const HandleChange& change);
		void FinishDrag();
		void CancelDrag();
		// A framebuffer position as a position in the last frame's view rectangle, which may lie outside it.
		ViewPoint ToView(double x, double y) const noexcept;
		// The pixel of the view rectangle a world point lands on, or none behind the camera.
		static std::optional<ViewPoint> Project(const VulkanContext::RenderedCameraView& rendered, Vec3 point) noexcept;
		void AddHandleLines(std::vector<DebugLineVertex>& lines, Scene& scene) const;

		EditorSession& m_Editor;
		EditorCamera m_Camera;
		VulkanContext::CameraViewBuilder m_Builder;
		bool m_Placed = false;
		std::vector<ECS::EntityRef> m_Selection;
		std::vector<ECS::EntityRef> m_Hidden;
		std::vector<ECS::EntityRef> m_Locked;
		bool m_Grid = true;
		std::optional<Gesture> m_Gesture;
		EditorTool m_Tool = EditorTool::Move;
		HandleSpace m_Space = HandleSpace::World;
		// The handle part under the cursor, drawn highlighted.
		HandlePart m_Hover = HandlePart::None;
		std::optional<Drag> m_Drag;
		float m_ContentScale = 1.0f;
		// The last presented frame's camera, for the selection box drawn before the next.
		std::optional<VulkanContext::RenderedCameraView> m_Rendered;
		// Drawable pixels per framebuffer pixel, which differ only while a resize is under way.
		double m_ScaleX = 1.0;
		double m_ScaleY = 1.0;
		// The marks last given to the render world, as entities, so it is told only of changes.
		std::vector<ECS::Entity> m_MarkedSelection;
		std::vector<ECS::Entity> m_MarkedHidden;
		const RenderWorld* m_MarkedWorld = nullptr;
	};
}
