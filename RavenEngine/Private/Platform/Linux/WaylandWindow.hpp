#pragma once

#include "Raven/Platform/Window.hpp"

#include <chrono>
#include <cstdint>
#include <string>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;

namespace Raven
{
	class WaylandWindow final : public Window
	{
	public:
		explicit WaylandWindow(const WindowDesc& desc);
		~WaylandWindow() override;

		WaylandWindow(const WaylandWindow&) = delete;
		WaylandWindow& operator=(const WaylandWindow&) = delete;

		static bool CanConnect();

		void PollEvents() override;
		bool ShouldClose() const override;
		FramebufferState GetFramebufferState() const override;
		std::vector<const char*> GetRequiredVulkanInstanceExtensions() const override;
		VkSurfaceKHR CreateVulkanSurface(VkInstance instance) const override;
		const InputState& GetInputState() const override;
		float GetContentScale() const override;

	private:
		static void HandleRegistryGlobal(
			void* data, wl_registry* registry, std::uint32_t name,
			const char* interface, std::uint32_t version);
		static void HandleWmBasePing(void* data, xdg_wm_base* wmBase, std::uint32_t serial);
		static void HandleSurfaceConfigure(void* data, xdg_surface* surface, std::uint32_t serial);
		static void HandleToplevelConfigure(
			void* data, xdg_toplevel* toplevel, std::int32_t width,
			std::int32_t height, wl_array* states);
		static void HandleToplevelClose(void* data, xdg_toplevel* toplevel);
		static void HandleSeatCapabilities(
			void* data, wl_seat* seat, std::uint32_t capabilities);
		static void HandleSeatName(void* data, wl_seat* seat, const char* name);
		static void HandleKeyboardKeymap(
			void* data, wl_keyboard* keyboard, std::uint32_t format,
			std::int32_t fd, std::uint32_t size);
		static void HandleKeyboardEnter(
			void* data, wl_keyboard* keyboard, std::uint32_t serial,
			wl_surface* surface, wl_array* keys);
		static void HandleKeyboardLeave(
			void* data, wl_keyboard* keyboard, std::uint32_t serial, wl_surface* surface);
		static void HandleKeyboardKey(
			void* data, wl_keyboard* keyboard, std::uint32_t serial,
			std::uint32_t time, std::uint32_t key, std::uint32_t state);
		static void HandleKeyboardModifiers(
			void* data, wl_keyboard* keyboard, std::uint32_t serial,
			std::uint32_t depressed, std::uint32_t latched,
			std::uint32_t locked, std::uint32_t group);
		static void HandleKeyboardRepeatInfo(
			void* data, wl_keyboard* keyboard, std::int32_t rate, std::int32_t delay);
		static void HandlePointerEnter(
			void* data, wl_pointer* pointer, std::uint32_t serial,
			wl_surface* surface, wl_fixed_t x, wl_fixed_t y);
		static void HandlePointerLeave(
			void* data, wl_pointer* pointer, std::uint32_t serial, wl_surface* surface);
		static void HandlePointerMotion(
			void* data, wl_pointer* pointer, std::uint32_t time, wl_fixed_t x, wl_fixed_t y);
		static void HandlePointerButton(
			void* data, wl_pointer* pointer, std::uint32_t serial,
			std::uint32_t time, std::uint32_t button, std::uint32_t state);
		static void HandlePointerAxis(
			void* data, wl_pointer* pointer, std::uint32_t time,
			std::uint32_t axis, wl_fixed_t value);
		static void HandlePointerFrame(void* data, wl_pointer* pointer);
		static void HandlePointerAxisDiscrete(
			void* data, wl_pointer* pointer, std::uint32_t axis, std::int32_t discrete);
		static void HandlePointerAxisValue120(
			void* data, wl_pointer* pointer, std::uint32_t axis, std::int32_t value);
		static void HandlePointerAxisSource(
			void* data, wl_pointer* pointer, std::uint32_t source);
		static void HandlePointerAxisStop(
			void* data, wl_pointer* pointer, std::uint32_t time, std::uint32_t axis);
		static void HandlePointerAxisRelativeDirection(
			void* data, wl_pointer* pointer, std::uint32_t axis, std::uint32_t direction);

		void UpdateSeatCapabilities(std::uint32_t capabilities);
		void HandleKey(std::uint32_t evdevKey, bool down, bool repeated = false);
		void ApplyKeyboardRepeat();
		void ApplyPointerScroll();
		void SetEventError(const char* message);
		void ReleaseResources() noexcept;

		wl_display* m_Display = nullptr;
		wl_registry* m_Registry = nullptr;
		wl_compositor* m_Compositor = nullptr;
		xdg_wm_base* m_WmBase = nullptr;
		xdg_surface* m_XdgSurface = nullptr;
		xdg_toplevel* m_Toplevel = nullptr;
		wl_surface* m_Surface = nullptr;
		wl_seat* m_Seat = nullptr;
		wl_keyboard* m_Keyboard = nullptr;
		wl_pointer* m_Pointer = nullptr;
		xkb_context* m_XkbContext = nullptr;
		xkb_keymap* m_XkbKeymap = nullptr;
		xkb_state* m_XkbState = nullptr;

		std::uint32_t m_Width = 0;
		std::uint32_t m_Height = 0;
		std::uint64_t m_FramebufferRevision = 0;
		std::int32_t m_RepeatRate = 0;
		std::int32_t m_RepeatDelay = 0;
		Key m_RepeatKey = Key::Unknown;
		std::uint32_t m_RepeatEvdevKey = 0;
		std::chrono::steady_clock::time_point m_NextRepeat{};
		float m_AxisX = 0.0f;
		float m_AxisY = 0.0f;
		float m_DiscreteX = 0.0f;
		float m_DiscreteY = 0.0f;
		float m_Value120X = 0.0f;
		float m_Value120Y = 0.0f;
		bool m_HasSmoothScroll = false;
		bool m_HasDiscreteScroll = false;
		bool m_HasValue120Scroll = false;
		bool m_Configured = false;
		bool m_ShouldClose = false;
		std::string m_EventError;
		InputState m_Input{};
	};
}