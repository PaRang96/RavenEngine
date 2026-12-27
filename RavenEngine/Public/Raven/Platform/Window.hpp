#pragma once

#include "Raven/Core/Api.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

#include "Raven/Platform/Input.hpp"

namespace Raven
{
	struct WindowPosition
	{
		std::int32_t X = 0;
		std::int32_t Y = 0;
	};

	struct WindowDesc
	{
		std::string Title = "RavenEngine";
		std::uint32_t Width = 1280;
		std::uint32_t Height = 720;
		// Top-left corner in virtual-screen pixels (on macOS, points from the primary display's top-left,
		// the unit Width and Height use there); unset lets the system place the window.
		std::optional<WindowPosition> Position;
		// No frame, and kept above other windows, so Width x Height is the whole window (for
		// measurements that must cover one display). Linux requests topmost through EWMH, which depends
		// on window-manager support.
		bool Borderless = false;
	};

	struct FramebufferState
	{
		std::uint32_t Width = 0;
		std::uint32_t Height = 0;
		std::uint64_t Revision = 0;

		bool IsDrawable() const
		{
			return Width != 0 && Height != 0;
		}
	};

	// Where a focused text field types (docs/EditorDesign.md, section 3.4): the caret's rectangle in framebuffer
	// pixels, so the IME's candidate window opens beside it.
	struct TextInputArea
	{
		std::int32_t X = 0;
		std::int32_t Y = 0;
		std::int32_t Width = 1;
		std::int32_t Height = 1;

		bool operator==(const TextInputArea&) const = default;
	};

	// The pointer's look over the window. Hidden while the editor camera flies.
	enum class CursorShape : std::uint8_t
	{
		Arrow,
		Text,
		Hand,
		Move,
		ResizeHorizontal,
		ResizeVertical,
		// Top-left to bottom-right, and top-right to bottom-left.
		ResizeDiagonalDown,
		ResizeDiagonalUp,
		NotAllowed,
		Hidden,
	};

	class Window
	{
	public:

		virtual ~Window() = default;

		virtual void PollEvents() = 0;
		virtual bool ShouldClose() const = 0;

		// The only window size accessor (docs/RendererDesign.md, R7). Read on the window thread
		// after PollEvents().
		// Dimensions are drawable pixels; minimized/unavailable is 0 x 0.
		// Revision advances on size changes and is never consumed/reset.
		virtual FramebufferState GetFramebufferState() const = 0;

		virtual std::vector<const char*> 
			GetRequiredVulkanInstanceExtensions() const = 0;
		// Read on the window thread after this window's PollEvents().
		virtual const InputState& GetInputState() const = 0;
		// The display's scale for UI: 1 at 96 DPI on Windows. Backends that cannot tell return 1.
		virtual float GetContentScale() const { return 1.0f; }
		// The display's refresh rate in Hz, the maximum for an adaptive display; 0 when the backend cannot tell.
		virtual double GetRefreshRate() const { return 0.0; }
		// Turns the IME on at `area` while a text field has focus, and off with null, which also ends a composition,
		// so game keys never open one. Typed text arrives in InputState::Typed either way. Backends without an IME
		// ignore it. On the window thread.
		virtual void SetTextInput(const TextInputArea* area) { static_cast<void>(area); }
		// Drops the IME's open composition without delivering it: a text field that lost focus has kept what it
		// showed, and the next field must not receive it again.
		virtual void CancelComposition() {}
		virtual void SetCursorShape(CursorShape shape) { static_cast<void>(shape); }
		// Called on the window thread when the system ends the user's session (shutdown, restart, sign-out) and may end
		// the process as soon as the handler returns, so unsaved work is written inside it. It must not throw and has a
		// few seconds. ShouldClose() is true afterwards. Only Windows calls it; a Mac's log-out closes the window instead.
		virtual void SetSessionEndHandler(std::function<void()> handler) { static_cast<void>(handler); }

		virtual VkSurfaceKHR CreateVulkanSurface(VkInstance instance) const = 0;

		RAVEN_API static std::unique_ptr<Window>
			Create(const WindowDesc& desc = WindowDesc());

	private:

	};
}
