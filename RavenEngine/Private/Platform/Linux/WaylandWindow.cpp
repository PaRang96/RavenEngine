#define VK_USE_PLATFORM_WAYLAND_KHR
#include "Platform/Linux/WaylandWindow.hpp"

#include <vulkan/vulkan.h>

#include "Platform/Linux/LinuxKeyCodes.hpp"

#include <linux/input-event-codes.h>
#include <wayland-client-protocol.h>
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

namespace Raven
{
	namespace
	{
		constexpr std::uint32_t MaxCompositorVersion = 4;
		constexpr std::uint32_t MaxSeatVersion = 7;
		constexpr std::uint32_t MaxPointerVersion = 8;
		constexpr double ScrollPixelsPerStep = 40.0;

		void DestroyKeyboard(wl_keyboard*& keyboard)
		{
			if (!keyboard)
				return;
			if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
				wl_keyboard_release(keyboard);
			else
				wl_keyboard_destroy(keyboard);
			keyboard = nullptr;
		}

		void DestroyPointer(wl_pointer*& pointer)
		{
			if (!pointer)
				return;
			if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION)
				wl_pointer_release(pointer);
			else
				wl_pointer_destroy(pointer);
			pointer = nullptr;
		}

		void DestroySeat(wl_seat*& seat)
		{
			if (!seat)
				return;
			if (wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION)
				wl_seat_release(seat);
			else
				wl_seat_destroy(seat);
			seat = nullptr;
		}

		void DestroyRegistry(wl_registry*& registry)
		{
			if (!registry)
				return;
			wl_registry_destroy(registry);
			registry = nullptr;
		}

		void DestroyCompositor(wl_compositor*& compositor)
		{
			if (!compositor)
				return;
			wl_compositor_destroy(compositor);
			compositor = nullptr;
		}

		void DestroyWmBase(xdg_wm_base*& wmBase)
		{
			if (!wmBase)
				return;
			xdg_wm_base_destroy(wmBase);
			wmBase = nullptr;
		}

		bool TranslatePointerButton(std::uint32_t code, MouseButton& button)
		{
			switch (code)
			{
			case BTN_LEFT: button = MouseButton::Left; return true;
			case BTN_RIGHT: button = MouseButton::Right; return true;
			case BTN_MIDDLE: button = MouseButton::Middle; return true;
			case BTN_SIDE: button = MouseButton::X1; return true;
			case BTN_EXTRA: button = MouseButton::X2; return true;
			default: return false;
			}
		}

	}

	WaylandWindow::WaylandWindow(const WindowDesc& desc)
		: m_Width(desc.Width), m_Height(desc.Height)
	{
		static const wl_registry_listener registryListener{
			.global = &WaylandWindow::HandleRegistryGlobal,
			.global_remove = nullptr,
		};
		static const xdg_wm_base_listener wmBaseListener{
			.ping = &WaylandWindow::HandleWmBasePing,
		};
		static const xdg_surface_listener surfaceListener{
			.configure = &WaylandWindow::HandleSurfaceConfigure,
		};
		static const xdg_toplevel_listener toplevelListener{
			.configure = &WaylandWindow::HandleToplevelConfigure,
			.close = &WaylandWindow::HandleToplevelClose,
			.configure_bounds = nullptr,
			.wm_capabilities = nullptr,
		};
		m_Display = wl_display_connect(nullptr);
		if (!m_Display)
			throw std::runtime_error("Could not connect to the Wayland compositor");
		m_Input.Focused = false;

		m_Registry = wl_display_get_registry(m_Display);
		if (!m_Registry)
		{
			ReleaseResources();
			throw std::runtime_error("Could not get the Wayland registry");
		}
		if (wl_registry_add_listener(m_Registry, &registryListener, this) < 0 ||
			wl_display_roundtrip(m_Display) < 0)
		{
			const std::string error = "Could not enumerate Wayland globals";
			ReleaseResources();
			throw std::runtime_error(error);
		}
		if (!m_Compositor || !m_WmBase)
		{
			ReleaseResources();
			throw std::runtime_error("Wayland compositor does not provide xdg-shell");
		}

		m_XkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		if (!m_XkbContext)
		{
			ReleaseResources();
			throw std::runtime_error("Could not create the XKB context");
		}

		xdg_wm_base_add_listener(m_WmBase, &wmBaseListener, this);
		m_Surface = wl_compositor_create_surface(m_Compositor);
		if (!m_Surface)
		{
			ReleaseResources();
			throw std::runtime_error("Could not create the Wayland surface");
		}
		m_XdgSurface = xdg_wm_base_get_xdg_surface(m_WmBase, m_Surface);
		if (!m_XdgSurface)
		{
			ReleaseResources();
			throw std::runtime_error("Could not create the xdg surface");
		}
		xdg_surface_add_listener(m_XdgSurface, &surfaceListener, this);
		m_Toplevel = xdg_surface_get_toplevel(m_XdgSurface);
		if (!m_Toplevel)
		{
			ReleaseResources();
			throw std::runtime_error("Could not create the xdg toplevel");
		}
		xdg_toplevel_add_listener(m_Toplevel, &toplevelListener, this);
		xdg_toplevel_set_title(m_Toplevel, desc.Title.c_str());
		xdg_toplevel_set_app_id(m_Toplevel, "RavenEngine");
		// xdg-shell does not let clients choose an absolute position or force
		// a window above other windows. The compositor also owns decorations.
		xdg_surface_set_window_geometry(
			m_XdgSurface, 0, 0,
			static_cast<std::int32_t>(std::min<std::uint32_t>(
				desc.Width, static_cast<std::uint32_t>(INT32_MAX))),
			static_cast<std::int32_t>(std::min<std::uint32_t>(
				desc.Height, static_cast<std::uint32_t>(INT32_MAX))));
		wl_surface_commit(m_Surface);
		if (wl_display_flush(m_Display) < 0 && errno != EAGAIN)
		{
			ReleaseResources();
			throw std::runtime_error("Could not send initial Wayland surface requests");
		}
	}

	WaylandWindow::~WaylandWindow()
	{
		ReleaseResources();
	}

	void WaylandWindow::ReleaseResources() noexcept
	{
		DestroyPointer(m_Pointer);
		DestroyKeyboard(m_Keyboard);
		DestroySeat(m_Seat);
		if (m_Toplevel)
			xdg_toplevel_destroy(m_Toplevel);
		if (m_XdgSurface)
			xdg_surface_destroy(m_XdgSurface);
		if (m_Surface)
			wl_surface_destroy(m_Surface);
		DestroyWmBase(m_WmBase);
		DestroyCompositor(m_Compositor);
		DestroyRegistry(m_Registry);
		if (m_XkbState)
			xkb_state_unref(m_XkbState);
		if (m_XkbKeymap)
			xkb_keymap_unref(m_XkbKeymap);
		if (m_XkbContext)
			xkb_context_unref(m_XkbContext);
		if (m_Display)
		{
			wl_display_flush(m_Display);
			wl_display_disconnect(m_Display);
			m_Display = nullptr;
		}
	}

	bool WaylandWindow::CanConnect()
	{
		wl_display* display = wl_display_connect(nullptr);
		if (!display)
			return false;
		wl_display_disconnect(display);
		return true;
	}

	void WaylandWindow::PollEvents()
	{
		if (!m_Display || m_ShouldClose)
			return;

		m_Input.ClearTransientState();
		if (wl_display_dispatch_pending(m_Display) < 0)
			throw std::runtime_error("Wayland event dispatch failed");

		while (wl_display_prepare_read(m_Display) != 0)
			if (wl_display_dispatch_pending(m_Display) < 0)
				throw std::runtime_error("Wayland event dispatch failed");

		const int flushResult = wl_display_flush(m_Display);
		if (flushResult < 0 && errno != EAGAIN)
		{
			wl_display_cancel_read(m_Display);
			throw std::runtime_error("Could not flush Wayland requests");
		}

		pollfd descriptor{};
		descriptor.fd = wl_display_get_fd(m_Display);
		descriptor.events = POLLIN;
		const int ready = poll(&descriptor, 1, 0);
		if (ready < 0)
		{
			wl_display_cancel_read(m_Display);
			if (errno == EINTR)
				return;
			throw std::runtime_error("Could not poll the Wayland connection");
		}
		if (ready == 0)
		{
			wl_display_cancel_read(m_Display);
		}
		else if ((descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
		{
			wl_display_cancel_read(m_Display);
			throw std::runtime_error("Wayland compositor connection was closed");
		}
		else if ((descriptor.revents & POLLIN) != 0)
		{
			if (wl_display_read_events(m_Display) < 0)
				throw std::runtime_error("Could not read Wayland events");
		}
		else
		{
			wl_display_cancel_read(m_Display);
		}

		if (wl_display_dispatch_pending(m_Display) < 0)
			throw std::runtime_error("Wayland event dispatch failed");
		if (!m_EventError.empty())
			throw std::runtime_error(m_EventError);
		ApplyKeyboardRepeat();
		ApplyPointerScroll();
	}

	bool WaylandWindow::ShouldClose() const
	{
		return m_ShouldClose;
	}

	FramebufferState WaylandWindow::GetFramebufferState() const
	{
		return m_Configured
			? FramebufferState{ m_Width, m_Height, m_FramebufferRevision }
			: FramebufferState{};
	}

	std::vector<const char*> WaylandWindow::GetRequiredVulkanInstanceExtensions() const
	{
		return {
			VK_KHR_SURFACE_EXTENSION_NAME,
			VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME
		};
	}

	VkSurfaceKHR WaylandWindow::CreateVulkanSurface(VkInstance instance) const
	{
		VkWaylandSurfaceCreateInfoKHR createInfo{};
		createInfo.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
		createInfo.display = m_Display;
		createInfo.surface = m_Surface;

		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const VkResult result =
			vkCreateWaylandSurfaceKHR(instance, &createInfo, nullptr, &surface);
		if (result != VK_SUCCESS)
			throw std::runtime_error(
				"vkCreateWaylandSurfaceKHR failed: " + std::to_string(result));
		return surface;
	}

	const InputState& WaylandWindow::GetInputState() const
	{
		return m_Input;
	}

	float WaylandWindow::GetContentScale() const
	{
		return 1.0f;
	}

	void WaylandWindow::HandleRegistryGlobal(
		void* data, wl_registry* registry, std::uint32_t name,
		const char* interface, std::uint32_t version)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		if (std::strcmp(interface, wl_compositor_interface.name) == 0 && !window.m_Compositor)
		{
			window.m_Compositor = static_cast<wl_compositor*>(wl_registry_bind(
				registry, name, &wl_compositor_interface,
				std::min(version, MaxCompositorVersion)));
		}
		else if (std::strcmp(interface, xdg_wm_base_interface.name) == 0 && !window.m_WmBase)
		{
			window.m_WmBase = static_cast<xdg_wm_base*>(wl_registry_bind(
				registry, name, &xdg_wm_base_interface, 1));
		}
		else if (std::strcmp(interface, wl_seat_interface.name) == 0 && !window.m_Seat)
		{
			static const wl_seat_listener seatListener{
				.capabilities = &WaylandWindow::HandleSeatCapabilities,
				.name = &WaylandWindow::HandleSeatName,
			};
			window.m_Seat = static_cast<wl_seat*>(wl_registry_bind(
				registry, name, &wl_seat_interface,
				std::min(version, MaxSeatVersion)));
			if (window.m_Seat)
				wl_seat_add_listener(window.m_Seat, &seatListener, &window);
		}
	}

	void WaylandWindow::HandleWmBasePing(
		void*, xdg_wm_base* wmBase, std::uint32_t serial)
	{
		xdg_wm_base_pong(wmBase, serial);
	}

	void WaylandWindow::HandleSurfaceConfigure(
		void* data, xdg_surface* surface, std::uint32_t serial)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		xdg_surface_ack_configure(surface, serial);
		if (!window.m_Configured)
		{
			window.m_Configured = true;
			++window.m_FramebufferRevision;
		}
	}

	void WaylandWindow::HandleToplevelConfigure(
		void* data, xdg_toplevel*, std::int32_t width,
		std::int32_t height, wl_array*)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		const std::uint32_t newWidth = width > 0
			? static_cast<std::uint32_t>(width) : window.m_Width;
		const std::uint32_t newHeight = height > 0
			? static_cast<std::uint32_t>(height) : window.m_Height;
		if (window.m_Width != newWidth || window.m_Height != newHeight)
		{
			window.m_Width = newWidth;
			window.m_Height = newHeight;
			if (window.m_Configured)
				++window.m_FramebufferRevision;
		}
	}

	void WaylandWindow::HandleToplevelClose(void* data, xdg_toplevel*)
	{
		static_cast<WaylandWindow*>(data)->m_ShouldClose = true;
	}

	void WaylandWindow::HandleSeatCapabilities(
		void* data, wl_seat*, std::uint32_t capabilities)
	{
		static_cast<WaylandWindow*>(data)->UpdateSeatCapabilities(capabilities);
	}

	void WaylandWindow::HandleSeatName(void*, wl_seat*, const char*)
	{
	}

	void WaylandWindow::HandleKeyboardKeymap(
		void* data, wl_keyboard*, std::uint32_t format,
		std::int32_t fd, std::uint32_t size)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0)
		{
			close(fd);
			window.SetEventError("Wayland compositor provided an unsupported keymap");
			return;
		}

		void* mapping = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
		close(fd);
		if (mapping == MAP_FAILED)
		{
			window.SetEventError("Could not map the Wayland keyboard keymap");
			return;
		}

		xkb_keymap* keymap = xkb_keymap_new_from_string(
			window.m_XkbContext, static_cast<const char*>(mapping),
			XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
		munmap(mapping, size);
		if (!keymap)
		{
			window.SetEventError("Could not compile the Wayland keyboard keymap");
			return;
		}

		xkb_state* state = xkb_state_new(keymap);
		if (!state)
		{
			xkb_keymap_unref(keymap);
			window.SetEventError("Could not create the Wayland keyboard state");
			return;
		}
		if (window.m_XkbState)
			xkb_state_unref(window.m_XkbState);
		if (window.m_XkbKeymap)
			xkb_keymap_unref(window.m_XkbKeymap);
		window.m_XkbKeymap = keymap;
		window.m_XkbState = state;
		window.m_RepeatKey = Key::Unknown;
	}

	void WaylandWindow::HandleKeyboardEnter(
		void* data, wl_keyboard*, std::uint32_t, wl_surface*, wl_array*)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_Input.Focused = true;
		window.m_RepeatKey = Key::Unknown;
	}

	void WaylandWindow::HandleKeyboardLeave(
		void* data, wl_keyboard*, std::uint32_t, wl_surface*)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_Input.Focused = false;
		window.m_Input.HandleFocusLost();
		window.m_RepeatKey = Key::Unknown;
	}

	void WaylandWindow::HandleKeyboardKey(
		void* data, wl_keyboard*, std::uint32_t, std::uint32_t,
		std::uint32_t key, std::uint32_t state)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.HandleKey(key, state == WL_KEYBOARD_KEY_STATE_PRESSED);
	}

	void WaylandWindow::HandleKeyboardModifiers(
		void* data, wl_keyboard*, std::uint32_t,
		std::uint32_t depressed, std::uint32_t latched,
		std::uint32_t locked, std::uint32_t group)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		if (window.m_XkbState)
			xkb_state_update_mask(window.m_XkbState, depressed, latched, locked,
				0, 0, group);
	}

	void WaylandWindow::HandleKeyboardRepeatInfo(
		void* data, wl_keyboard*, std::int32_t rate, std::int32_t delay)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_RepeatRate = std::max(rate, 0);
		window.m_RepeatDelay = std::max(delay, 0);
		if (window.m_RepeatRate == 0)
			window.m_RepeatKey = Key::Unknown;
	}

	void WaylandWindow::HandlePointerEnter(
		void* data, wl_pointer*, std::uint32_t,
		wl_surface*, wl_fixed_t x, wl_fixed_t y)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_Input.ResetCursorTracking();
		window.m_Input.SetCursorPosition(wl_fixed_to_int(x), wl_fixed_to_int(y));
	}

	void WaylandWindow::HandlePointerLeave(
		void* data, wl_pointer*, std::uint32_t, wl_surface*)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_Input.ReleaseAllMouseButtons();
		window.m_Input.ResetCursorTracking();
	}

	void WaylandWindow::HandlePointerMotion(
		void* data, wl_pointer*, std::uint32_t, wl_fixed_t x, wl_fixed_t y)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		window.m_Input.SetCursorPosition(wl_fixed_to_int(x), wl_fixed_to_int(y));
	}

	void WaylandWindow::HandlePointerButton(
		void* data, wl_pointer*, std::uint32_t, std::uint32_t,
		std::uint32_t buttonCode, std::uint32_t state)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		MouseButton button{};
		if (!TranslatePointerButton(buttonCode, button))
			return;

		if (state == WL_POINTER_BUTTON_STATE_PRESSED)
		{
			const FramebufferState framebuffer = window.GetFramebufferState();
			window.m_Input.PressMouseButton({
				button,
				window.m_Input.CursorX,
				window.m_Input.CursorY,
				framebuffer.Width,
				framebuffer.Height });
		}
		else
		{
			window.m_Input.SetMouseButtonDown(button, false);
		}
	}

	void WaylandWindow::HandlePointerAxis(
		void* data, wl_pointer*, std::uint32_t,
		std::uint32_t axis, wl_fixed_t value)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		const float steps = static_cast<float>(
			-wl_fixed_to_double(value) / ScrollPixelsPerStep);
		if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
			window.m_AxisY += steps;
		else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL)
			window.m_AxisX += steps;
		window.m_HasSmoothScroll = true;
	}

	void WaylandWindow::HandlePointerFrame(void* data, wl_pointer*)
	{
		static_cast<WaylandWindow*>(data)->ApplyPointerScroll();
	}

	void WaylandWindow::HandlePointerAxisDiscrete(
		void* data, wl_pointer*, std::uint32_t axis, std::int32_t discrete)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
			window.m_DiscreteY -= static_cast<float>(discrete);
		else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL)
			window.m_DiscreteX -= static_cast<float>(discrete);
		window.m_HasDiscreteScroll = true;
	}

	void WaylandWindow::HandlePointerAxisValue120(
		void* data, wl_pointer*, std::uint32_t axis, std::int32_t value)
	{
		auto& window = *static_cast<WaylandWindow*>(data);
		if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL)
			window.m_Value120Y -= static_cast<float>(value) / 120.0f;
		else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL)
			window.m_Value120X -= static_cast<float>(value) / 120.0f;
		window.m_HasValue120Scroll = true;
	}

	void WaylandWindow::HandlePointerAxisSource(void*, wl_pointer*, std::uint32_t)
	{
	}

	void WaylandWindow::HandlePointerAxisStop(
		void*, wl_pointer*, std::uint32_t, std::uint32_t)
	{
	}

	void WaylandWindow::HandlePointerAxisRelativeDirection(
		void*, wl_pointer*, std::uint32_t, std::uint32_t)
	{
	}

	void WaylandWindow::UpdateSeatCapabilities(std::uint32_t capabilities)
	{
		static const wl_keyboard_listener keyboardListener{
			.keymap = &WaylandWindow::HandleKeyboardKeymap,
			.enter = &WaylandWindow::HandleKeyboardEnter,
			.leave = &WaylandWindow::HandleKeyboardLeave,
			.key = &WaylandWindow::HandleKeyboardKey,
			.modifiers = &WaylandWindow::HandleKeyboardModifiers,
			.repeat_info = &WaylandWindow::HandleKeyboardRepeatInfo,
		};
		static const wl_pointer_listener pointerListener{
			.enter = &WaylandWindow::HandlePointerEnter,
			.leave = &WaylandWindow::HandlePointerLeave,
			.motion = &WaylandWindow::HandlePointerMotion,
			.button = &WaylandWindow::HandlePointerButton,
			.axis = &WaylandWindow::HandlePointerAxis,
			.frame = &WaylandWindow::HandlePointerFrame,
			.axis_source = &WaylandWindow::HandlePointerAxisSource,
			.axis_stop = &WaylandWindow::HandlePointerAxisStop,
			.axis_discrete = &WaylandWindow::HandlePointerAxisDiscrete,
			.axis_value120 = &WaylandWindow::HandlePointerAxisValue120,
			.axis_relative_direction = &WaylandWindow::HandlePointerAxisRelativeDirection,
		};

		if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && !m_Keyboard)
		{
			m_Keyboard = wl_seat_get_keyboard(m_Seat);
			if (m_Keyboard)
				wl_keyboard_add_listener(m_Keyboard, &keyboardListener, this);
		}
		else if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0 && m_Keyboard)
		{
			m_Input.Focused = false;
			m_Input.HandleFocusLost();
			m_RepeatKey = Key::Unknown;
			DestroyKeyboard(m_Keyboard);
		}

		if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && !m_Pointer)
		{
			m_Pointer = wl_seat_get_pointer(m_Seat);
			if (m_Pointer)
			{
				wl_pointer_add_listener(m_Pointer, &pointerListener, this);
			}
		}
		else if ((capabilities & WL_SEAT_CAPABILITY_POINTER) == 0 && m_Pointer)
		{
			m_Input.ReleaseAllMouseButtons();
			DestroyPointer(m_Pointer);
		}
	}

	void WaylandWindow::HandleKey(std::uint32_t evdevKey, bool down, bool repeated)
	{
		if (!m_XkbState || evdevKey > UINT32_MAX - 8)
			return;

		const xkb_keycode_t keycode = static_cast<xkb_keycode_t>(evdevKey + 8);
		const Key key = TranslateXcbKeycode(keycode);
		xkb_state_update_key(
			m_XkbState, keycode, down ? XKB_KEY_DOWN : XKB_KEY_UP);

		if (down)
		{
			if (repeated)
				m_Input.RepeatKey(key);
			else
				m_Input.SetKeyDown(key, true);

			if (!repeated && m_RepeatRate > 0 &&
				xkb_keymap_key_repeats(m_XkbKeymap, keycode))
			{
				m_RepeatKey = key;
				m_RepeatEvdevKey = evdevKey;
				m_NextRepeat = std::chrono::steady_clock::now() +
					std::chrono::milliseconds(m_RepeatDelay);
			}

			const std::uint32_t unicodeSymbol =
				xkb_state_key_get_utf32(m_XkbState, keycode);
			if (unicodeSymbol >= 0x20 &&
				!(unicodeSymbol >= 0x7f && unicodeSymbol <= 0x9f))
			{
				char text[64]{};
				const int length = xkb_state_key_get_utf8(
					m_XkbState, keycode, text, sizeof(text));
				if (length > 0)
					m_Input.AddTypedText(std::string_view(
						text, std::min<std::size_t>(static_cast<std::size_t>(length), sizeof(text) - 1)));
			}
		}
		else
		{
			m_Input.SetKeyDown(key, false);
			if (key == m_RepeatKey)
				m_RepeatKey = Key::Unknown;
		}
	}

	void WaylandWindow::ApplyKeyboardRepeat()
	{
		if (m_RepeatKey == Key::Unknown || m_RepeatRate <= 0 || !m_Input.Focused)
			return;

		const auto now = std::chrono::steady_clock::now();
		const auto interval = std::chrono::duration<double>(1.0 / m_RepeatRate);
		while (now >= m_NextRepeat)
		{
			HandleKey(m_RepeatEvdevKey, true, true);
			m_NextRepeat += std::chrono::duration_cast<
				std::chrono::steady_clock::duration>(interval);
			if (m_RepeatKey == Key::Unknown)
				break;
		}
	}

	void WaylandWindow::ApplyPointerScroll()
	{
		if (m_HasValue120Scroll)
			m_Input.AddScroll(m_Value120X, m_Value120Y);
		else if (m_HasDiscreteScroll)
			m_Input.AddScroll(m_DiscreteX, m_DiscreteY);
		else if (m_HasSmoothScroll)
			m_Input.AddScroll(m_AxisX, m_AxisY);

		m_AxisX = m_AxisY = 0.0f;
		m_DiscreteX = m_DiscreteY = 0.0f;
		m_Value120X = m_Value120Y = 0.0f;
		m_HasSmoothScroll = false;
		m_HasDiscreteScroll = false;
		m_HasValue120Scroll = false;
	}

	void WaylandWindow::SetEventError(const char* message)
	{
		if (m_EventError.empty())
			m_EventError = message;
	}

}
