#include "Raven/Platform/Window.hpp"
#include "../RavenEngine/Private/Input/InputRouter.hpp"
#include "Support/Check.hpp"

#include <xcb/xcb.h>

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace RavenTests
{
	using namespace Raven;

	namespace
	{
		struct FreeDeleter
		{
			void operator()(void* pointer) const noexcept
			{
				std::free(pointer);
			}
		};

		template <typename T>
		using XcbReply = std::unique_ptr<T, FreeDeleter>;

		class ScopedWaylandDisabled
		{
		public:
			ScopedWaylandDisabled()
			{
				if (const char* value = std::getenv("WAYLAND_DISPLAY"))
				{
					m_HadValue = true;
					m_Value = value;
				}
				unsetenv("WAYLAND_DISPLAY");
			}

			~ScopedWaylandDisabled()
			{
				if (m_HadValue)
					setenv("WAYLAND_DISPLAY", m_Value.c_str(), 1);
			}

		private:
			bool m_HadValue = false;
			std::string m_Value;
		};

		xcb_atom_t InternAtom(xcb_connection_t* connection, const char* name)
		{
			const auto cookie = xcb_intern_atom(
				connection, 0, static_cast<std::uint16_t>(std::strlen(name)), name);
			XcbReply<xcb_intern_atom_reply_t> reply(
				xcb_intern_atom_reply(connection, cookie, nullptr));
			return reply ? reply->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
		}

		bool HasTitle(xcb_connection_t* connection, xcb_window_t window, const char* title)
		{
			XcbReply<xcb_get_property_reply_t> reply(xcb_get_property_reply(
				connection,
				xcb_get_property(connection, 0, window, XCB_ATOM_WM_NAME,
					XCB_ATOM_STRING, 0, 128),
				nullptr));
			if (!reply || reply->format != 8)
				return false;
			const int length = xcb_get_property_value_length(reply.get());
			return length > 0 &&
				std::string(static_cast<const char*>(xcb_get_property_value(reply.get())),
					static_cast<std::size_t>(length)) == title;
		}

		xcb_window_t FindWindow(
			xcb_connection_t* connection, xcb_window_t root, const char* title, int depth = 0)
		{
			if (depth > 16)
				return XCB_WINDOW_NONE;

			XcbReply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(
				connection, xcb_query_tree(connection, root), nullptr));
			if (!tree)
				return XCB_WINDOW_NONE;

			const auto* children = xcb_query_tree_children(tree.get());
			const int count = xcb_query_tree_children_length(tree.get());
			for (int index = 0; index < count; ++index)
			{
				if (HasTitle(connection, children[index], title))
					return children[index];
				if (const auto nested = FindWindow(
					connection, children[index], title, depth + 1);
					nested != XCB_WINDOW_NONE)
					return nested;
			}
			return XCB_WINDOW_NONE;
		}

		void Synchronize(xcb_connection_t* connection)
		{
			XcbReply<xcb_get_input_focus_reply_t> reply(xcb_get_input_focus_reply(
				connection, xcb_get_input_focus(connection), nullptr));
		}

		void SendFocusEvent(
			xcb_connection_t* connection, xcb_window_t window, std::uint8_t responseType)
		{
			xcb_focus_in_event_t event{};
			event.response_type = responseType;
			event.detail = XCB_NOTIFY_DETAIL_ANCESTOR;
			event.event = window;
			event.mode = XCB_NOTIFY_MODE_NORMAL;
			xcb_send_event(
				connection, 0, window, XCB_EVENT_MASK_FOCUS_CHANGE,
				reinterpret_cast<const char*>(&event));
			xcb_flush(connection);
			Synchronize(connection);
		}

		void SendKeyPress(
			xcb_connection_t* connection, xcb_window_t window,
			xcb_window_t root, xcb_timestamp_t time)
		{
			xcb_key_press_event_t event{};
			event.response_type = XCB_KEY_PRESS;
			event.detail = 38; // X11 keycode for the physical A position on evdev keyboards.
			event.time = time;
			event.root = root;
			event.event = window;
			event.same_screen = 1;
			xcb_send_event(
				connection, 0, window, XCB_EVENT_MASK_KEY_PRESS,
				reinterpret_cast<const char*>(&event));
			xcb_flush(connection);
		}
	}

	int RunLinuxPlatformTests()
	{
		if (!std::getenv("DISPLAY"))
		{
			std::printf("LinuxPlatformTests: skipped (DISPLAY is unset)\n");
			return 0;
		}

		int screenIndex = 0;
		xcb_connection_t* connection = xcb_connect(nullptr, &screenIndex);
		if (!connection || xcb_connection_has_error(connection))
		{
			if (connection)
				xcb_disconnect(connection);
			std::printf("LinuxPlatformTests: skipped (X server unavailable)\n");
			return 0;
		}
		std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connectionOwner(
			connection, &xcb_disconnect);

		return Run("LinuxPlatformTests", [&]
		{
			xcb_screen_iterator_t screens =
				xcb_setup_roots_iterator(xcb_get_setup(connection));
			for (int index = 0; index < screenIndex && screens.rem > 0; ++index)
				xcb_screen_next(&screens);
			const xcb_screen_t* screen = screens.rem > 0 ? screens.data : nullptr;
			if (!screen)
			{
				RAVEN_CHECK(false);
				return;
			}

			constexpr char title[] = "RavenEngine-L4-Native-Platform-Test";
			WindowDesc description;
			description.Title = title;
			description.Width = 320;
			description.Height = 200;
			description.Position = WindowPosition{ 37, 53 };
			description.Borderless = true;
			std::unique_ptr<Window> window;
			{
				ScopedWaylandDisabled disableWayland;
				window = Window::Create(description);
			}
			window->PollEvents();

			InputRouter router(false);
			RAVEN_CHECK(!router.GetDisplayName(
				{ InputCode::FromKey(Key::Q), Modifier::None }).empty());

			const xcb_window_t handle = FindWindow(connection, screen->root, title);
			RAVEN_CHECK(handle != XCB_WINDOW_NONE);
			if (handle == XCB_WINDOW_NONE)
				return;

			const xcb_atom_t sizeHints = InternAtom(connection, "WM_SIZE_HINTS");
			XcbReply<xcb_get_property_reply_t> position(xcb_get_property_reply(
				connection,
				xcb_get_property(connection, 0, handle, XCB_ATOM_WM_NORMAL_HINTS,
					sizeHints, 0, 18),
				nullptr));
			RAVEN_CHECK(position && position->format == 32 && position->value_len >= 3);
			if (position && position->format == 32 && position->value_len >= 3)
			{
				const auto* hints =
					static_cast<const std::uint32_t*>(xcb_get_property_value(position.get()));
				RAVEN_CHECK((hints[0] & 1u) != 0);
				RAVEN_CHECK(static_cast<std::int32_t>(hints[1]) == 37);
				RAVEN_CHECK(static_cast<std::int32_t>(hints[2]) == 53);
			}

			const xcb_atom_t motifHints = InternAtom(connection, "_MOTIF_WM_HINTS");
			XcbReply<xcb_get_property_reply_t> decorations(xcb_get_property_reply(
				connection,
				xcb_get_property(connection, 0, handle, motifHints, motifHints, 0, 5),
				nullptr));
			RAVEN_CHECK(decorations && decorations->format == 32 && decorations->value_len == 5);
			if (decorations && decorations->format == 32 && decorations->value_len == 5)
			{
				const auto* hints = static_cast<const std::uint32_t*>(
					xcb_get_property_value(decorations.get()));
				RAVEN_CHECK(hints[0] == 2 && hints[2] == 0);
			}

			SendFocusEvent(connection, handle, XCB_FOCUS_OUT);
			window->PollEvents();
			RAVEN_CHECK(!window->GetInputState().Focused);
			SendFocusEvent(connection, handle, XCB_FOCUS_IN);
			window->PollEvents();
			RAVEN_CHECK(window->GetInputState().Focused);

			SendKeyPress(connection, handle, screen->root, 1);
			SendKeyPress(connection, handle, screen->root, 2);
			Synchronize(connection);
			window->PollEvents();
			const auto& input = window->GetInputState();
			RAVEN_CHECK(input.Events.size() == 2);
			if (input.Events.size() == 2)
			{
				RAVEN_CHECK(input.Events[0].Transition == InputTransition::Pressed);
				RAVEN_CHECK(input.Events[1].Transition == InputTransition::Repeated);
			}

			SendFocusEvent(connection, handle, XCB_FOCUS_OUT);
			window->PollEvents();
			RAVEN_CHECK(!window->GetInputState().Focused);
			RAVEN_CHECK(!window->GetInputState().IsKeyDown(Key::A));
			RAVEN_CHECK(window->GetInputState().WasKeyReleased(Key::A));
		});
	}
}

int main()
{
	return RavenTests::RunLinuxPlatformTests();
}
