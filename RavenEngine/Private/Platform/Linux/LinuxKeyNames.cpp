#include "Platform/PlatformInput.hpp"
#include "Platform/Linux/LinuxKeyCodes.hpp"

#include <xcb/xcb.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-x11.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace Raven::Platform
{
	namespace
	{
		struct XcbDeleter
		{
			void operator()(xcb_connection_t* connection) const noexcept
			{
				if (connection)
					xcb_disconnect(connection);
			}
		};

		struct ContextDeleter
		{
			void operator()(xkb_context* context) const noexcept
			{
				if (context)
					xkb_context_unref(context);
			}
		};

		struct KeymapDeleter
		{
			void operator()(xkb_keymap* keymap) const noexcept
			{
				if (keymap)
					xkb_keymap_unref(keymap);
			}
		};

		struct StateDeleter
		{
			void operator()(xkb_state* state) const noexcept
			{
				if (state)
					xkb_state_unref(state);
			}
		};

		class NativeKeyboard
		{
		public:
			NativeKeyboard()
			{
				int screen = 0;
				m_Connection.reset(xcb_connect(nullptr, &screen));
				if (!m_Connection || xcb_connection_has_error(m_Connection.get()))
					return;

				m_Context.reset(xkb_context_new(XKB_CONTEXT_NO_FLAGS));
				if (!m_Context)
					return;

				if (!xkb_x11_setup_xkb_extension(
					m_Connection.get(),
					XKB_X11_MIN_MAJOR_XKB_VERSION,
					XKB_X11_MIN_MINOR_XKB_VERSION,
					XKB_X11_SETUP_XKB_EXTENSION_NO_FLAGS,
					nullptr, nullptr, nullptr, nullptr))
					return;

				m_Device = xkb_x11_get_core_keyboard_device_id(m_Connection.get());
				if (m_Device < 0)
					return;

				m_Keymap.reset(xkb_x11_keymap_new_from_device(
					m_Context.get(), m_Connection.get(), m_Device,
					XKB_KEYMAP_COMPILE_NO_FLAGS));
				if (!m_Keymap)
					return;
				BuildKeyCodes();
			}

			std::string GetName(Key key)
			{
				const auto index = static_cast<std::size_t>(key);
				if (!m_Connection || !m_Context || !m_Keymap ||
					index == 0 || index >= m_Names.size())
					return {};

				RefreshLayoutIfNeeded();
				if (m_CachedLayout == XKB_LAYOUT_INVALID)
					return {};
				const xkb_keycode_t keycode = m_KeyCodes[index];
				if (keycode == XKB_KEYCODE_INVALID)
					return {};

				if (!m_Names[index])
					m_Names[index] = ReadName(keycode, m_CachedLayout);
				return m_Names[index].value_or(std::string{});
			}

		private:
			void RefreshLayoutIfNeeded()
			{
				const auto now = std::chrono::steady_clock::now();
				if (m_CachedLayout != XKB_LAYOUT_INVALID && now < m_NextLayoutCheck)
					return;
				m_NextLayoutCheck = now + std::chrono::milliseconds(100);

				std::unique_ptr<xkb_state, StateDeleter> state(
					xkb_x11_state_new_from_device(
						m_Keymap.get(), m_Connection.get(), m_Device));
				if (!state)
					return;

				const xkb_layout_index_t layout =
					xkb_state_serialize_layout(state.get(), XKB_STATE_LAYOUT_EFFECTIVE);
				if (layout == XKB_LAYOUT_INVALID || layout == m_CachedLayout)
					return;

				if (!RefreshKeymap())
				{
					m_CachedLayout = XKB_LAYOUT_INVALID;
					return;
				}
				BuildKeyCodes();
				m_Names.fill({});
				m_CachedLayout = layout;
			}

			void BuildKeyCodes()
			{
				m_KeyCodes.fill(XKB_KEYCODE_INVALID);
				const xkb_keycode_t first = xkb_keymap_min_keycode(m_Keymap.get());
				const xkb_keycode_t last = xkb_keymap_max_keycode(m_Keymap.get());
				for (xkb_keycode_t code = first; code <= last; ++code)
				{
					const auto key = static_cast<std::size_t>(TranslateXcbKeycode(code));
					if (key != 0 && key < m_KeyCodes.size() &&
						m_KeyCodes[key] == XKB_KEYCODE_INVALID)
						m_KeyCodes[key] = code;
				}
			}

			bool RefreshKeymap()
			{
				std::unique_ptr<xkb_keymap, KeymapDeleter> keymap(
					xkb_x11_keymap_new_from_device(
						m_Context.get(), m_Connection.get(), m_Device,
						XKB_KEYMAP_COMPILE_NO_FLAGS));
				if (!keymap)
					return false;
				m_Keymap = std::move(keymap);
				return true;
			}

			std::string ReadName(xkb_keycode_t keycode, xkb_layout_index_t layout) const
			{
				const xkb_keysym_t* symbols = nullptr;
				const int count = xkb_keymap_key_get_syms_by_level(
					m_Keymap.get(), keycode, layout, 0, &symbols);
				if (count <= 0 || !symbols || symbols[0] == XKB_KEY_space)
					return {};

				std::array<char, 64> utf8{};
				const int length = xkb_keysym_to_utf8(
					xkb_keysym_to_upper(symbols[0]), utf8.data(), utf8.size());
				if (length <= 1)
					return {};
				return std::string(utf8.data(), static_cast<std::size_t>(length - 1));
			}

			std::unique_ptr<xcb_connection_t, XcbDeleter> m_Connection;
			std::unique_ptr<xkb_context, ContextDeleter> m_Context;
			std::unique_ptr<xkb_keymap, KeymapDeleter> m_Keymap;
			std::array<xkb_keycode_t, InputState::KeyCount> m_KeyCodes{};
			std::array<std::optional<std::string>, InputState::KeyCount> m_Names{};
			xkb_layout_index_t m_CachedLayout = XKB_LAYOUT_INVALID;
			std::int32_t m_Device = -1;
			std::chrono::steady_clock::time_point m_NextLayoutCheck{};
		};

		NativeKeyboard& Keyboard()
		{
			static NativeKeyboard keyboard;
			return keyboard;
		}

		std::mutex& KeyboardMutex()
		{
			static std::mutex mutex;
			return mutex;
		}
	}

	std::string GetNativeKeyName(Key key)
	{
		const std::scoped_lock lock(KeyboardMutex());
		return Keyboard().GetName(key);
	}
}
