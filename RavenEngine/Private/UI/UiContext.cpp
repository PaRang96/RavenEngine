#include "UI/UiContext.hpp"

#include "Raven/Assets/AssetRecord.hpp"

#include <yoga/Yoga.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <utility>

namespace Raven::UI
{
	namespace
	{
		constexpr std::uint32_t NoParent = 0xFFFFFFFFu;
		// Declared state not seen for this many frames is collected (UIDesign.md section 2).
		constexpr std::uint64_t KeepFrames = 2;
		// The toggle's box: a square of this many font sizes, then a gap.
		constexpr float ToggleBox = 1.0f;
		constexpr float ToggleGap = 0.5f;
		// A text field without a set width is this many font sizes wide.
		constexpr float FieldWidth = 12.0f;
		// The caret is shown for half of each blink.
		constexpr std::chrono::milliseconds BlinkPeriod{ 1060 };
		// One wheel notch scrolls this many logical pixels.
		constexpr float WheelStep = 48.0f;
		// The scroll bar at the end edge, and its shortest thumb.
		constexpr float BarWidth = 6.0f;
		constexpr float BarMargin = 2.0f;
		constexpr float BarMinThumb = 20.0f;
		using Rect = std::array<float, 4>;

		Rect Intersect(const Rect& a, const Rect& b) noexcept
		{
			return { std::max(a[0], b[0]), std::max(a[1], b[1]), std::min(a[2], b[2]), std::min(a[3], b[3]) };
		}

		bool IsEmpty(const Rect& rect) noexcept
		{
			return rect[2] <= rect[0] || rect[3] <= rect[1];
		}

		bool Contains(const Rect& rect, float x, float y) noexcept
		{
			return x >= rect[0] && y >= rect[1] && x < rect[2] && y < rect[3];
		}

		bool IsDeveloperKey(Key key) noexcept
		{
			return (key >= Key::F1 && key <= Key::F12) || (key >= Key::F13 && key <= Key::F24);
		}

		// Erases events, keeping each typed text's place among the events that remain.
		template <typename Predicate>
		void EraseEvents(InputState& input, Predicate erase)
		{
			std::uint32_t kept = 0;
			std::size_t typed = 0;
			for (std::size_t index = 0; index < input.Events.size(); ++index)
			{
				for (; typed < input.Typed.size() && input.Typed[typed].Before <= index; ++typed)
					input.Typed[typed].Before = kept;
				if (erase(input.Events[index]))
					continue;
				if (kept != index)
					input.Events[kept] = std::move(input.Events[index]);
				++kept;
			}
			for (; typed < input.Typed.size(); ++typed)
				input.Typed[typed].Before = kept;
			input.Events.resize(kept);
		}

		std::uint64_t Mix(std::uint64_t hash, std::string_view text) noexcept
		{
			for (const char character : text)
			{
				hash ^= static_cast<unsigned char>(character);
				hash *= 1099511628211ull;
			}
			return hash;
		}

		float ToLinear(float value) noexcept
		{
			value = std::clamp(value, 0.0f, 1.0f);
			return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
		}

		std::array<float, 4> Linear(const Color& color) noexcept
		{
			return { ToLinear(color.R), ToLinear(color.G), ToLinear(color.B), std::clamp(color.A, 0.0f, 1.0f) };
		}

		Color Shade(const Color& color, float amount) noexcept
		{
			// Toward white for positive amounts, toward black for negative ones.
			const float target = amount > 0.0f ? 1.0f : 0.0f;
			const float weight = std::abs(amount);
			return { color.R + (target - color.R) * weight, color.G + (target - color.G) * weight,
				color.B + (target - color.B) * weight, color.A };
		}

		bool Set(float value) noexcept
		{
			return !std::isnan(value);
		}

		YGJustify JustifyOf(Place place) noexcept
		{
			switch (place)
			{
			case Place::Center: return YGJustifyCenter;
			case Place::End: return YGJustifyFlexEnd;
			case Place::SpaceBetween: return YGJustifySpaceBetween;
			default: return YGJustifyFlexStart;
			}
		}

		YGAlign AlignOf(Place place) noexcept
		{
			switch (place)
			{
			case Place::Start: return YGAlignFlexStart;
			case Place::Center: return YGAlignCenter;
			case Place::End: return YGAlignFlexEnd;
			case Place::SpaceBetween: return YGAlignSpaceBetween;
			default: return YGAlignStretch;
			}
		}

		void Apply(YGNodeRef node, const Style& style)
		{
			YGNodeStyleSetFlexDirection(node, style.Direction == Flow::Row ? YGFlexDirectionRow : YGFlexDirectionColumn);
			YGNodeStyleSetJustifyContent(node, JustifyOf(style.Justify));
			YGNodeStyleSetAlignItems(node, AlignOf(style.Align));
			YGNodeStyleSetGap(node, YGGutterAll, style.Gap);
			YGNodeStyleSetPadding(node, YGEdgeStart, style.Padding.Start);
			YGNodeStyleSetPadding(node, YGEdgeTop, style.Padding.Top);
			YGNodeStyleSetPadding(node, YGEdgeEnd, style.Padding.End);
			YGNodeStyleSetPadding(node, YGEdgeBottom, style.Padding.Bottom);
			YGNodeStyleSetMargin(node, YGEdgeStart, style.Margin.Start);
			YGNodeStyleSetMargin(node, YGEdgeTop, style.Margin.Top);
			YGNodeStyleSetMargin(node, YGEdgeEnd, style.Margin.End);
			YGNodeStyleSetMargin(node, YGEdgeBottom, style.Margin.Bottom);
			YGNodeStyleSetBorder(node, YGEdgeAll, style.BorderWidth);
			if (Set(style.Width))
				YGNodeStyleSetWidth(node, style.Width);
			if (Set(style.Height))
				YGNodeStyleSetHeight(node, style.Height);
			if (Set(style.MinWidth))
				YGNodeStyleSetMinWidth(node, style.MinWidth);
			if (Set(style.MinHeight))
				YGNodeStyleSetMinHeight(node, style.MinHeight);
			if (Set(style.MaxWidth))
				YGNodeStyleSetMaxWidth(node, style.MaxWidth);
			if (Set(style.MaxHeight))
				YGNodeStyleSetMaxHeight(node, style.MaxHeight);
			YGNodeStyleSetFlexGrow(node, style.Grow);
			YGNodeStyleSetFlexShrink(node, style.Shrink);
			if (style.Absolute)
			{
				YGNodeStyleSetPositionType(node, YGPositionTypeAbsolute);
				if (Set(style.Start))
					YGNodeStyleSetPosition(node, YGEdgeStart, style.Start);
				if (Set(style.Top))
					YGNodeStyleSetPosition(node, YGEdgeTop, style.Top);
				if (Set(style.End))
					YGNodeStyleSetPosition(node, YGEdgeEnd, style.End);
				if (Set(style.Bottom))
					YGNodeStyleSetPosition(node, YGEdgeBottom, style.Bottom);
			}
		}

		struct MeasureContext
		{
			Text::TextSystem* Text = nullptr;
			const std::string* Content = nullptr;
			Text::TextStyle Style;
			float Scale = 1.0f;
			float Extra = 0.0f;
			// A text field: its width comes from the layout, not its text, so it never grows while typing.
			bool Field = false;
		};

		YGSize MeasureText(YGNodeConstRef node, float width, YGMeasureMode widthMode, float, YGMeasureMode)
		{
			const auto& context = *static_cast<const MeasureContext*>(YGNodeGetContext(node));
			if (context.Field)
			{
				const auto& sample = context.Text->Layout("Ag", context.Style);
				const float fieldWidth = widthMode == YGMeasureModeUndefined ?
					context.Style.Size / context.Scale * FieldWidth : width;
				const float fieldHeight = std::max(sample.Height, sample.LineHeight) / context.Scale;
				return { std::ceil(fieldWidth), std::ceil(fieldHeight) };
			}
			auto style = context.Style;
			if (widthMode != YGMeasureModeUndefined && style.WrapWidth > 0.0f)
				style.WrapWidth = std::max(1.0f, (width - context.Extra) * context.Scale);
			else
				style.WrapWidth = 0.0f;
			const auto& block = context.Text->Layout(*context.Content, style);
			float measured = block.Width / context.Scale + context.Extra;
			if (widthMode == YGMeasureModeAtMost)
				measured = std::min(measured, width);
			const float height = std::max(block.Height / context.Scale, context.Style.Size / context.Scale * 1.2f);
			return { std::ceil(measured), std::ceil(height) };
		}
	}

	UiContext::UiContext(Text::TextSystem& text)
		: m_Text(text)
	{
	}

	UiContext::~UiContext() = default;

	std::uint64_t UiContext::MakeId(std::string_view id, std::uint64_t key) const noexcept
	{
		std::uint64_t hash = m_Scopes.empty() ? 14695981039346656037ull : m_Elements[m_Scopes.back()].Id;
		hash = Mix(hash ^ 0x9E3779B97F4A7C15ull, id);
		if (key != 0)
			hash = (hash ^ key) * 1099511628211ull;
		return hash == 0 ? 1 : hash;
	}

	std::uint32_t UiContext::Add(std::uint64_t id, ElementKind kind, const Style& style, std::string_view content)
	{
		Element element;
		element.Id = id;
		element.Parent = m_Scopes.empty() ? NoParent : m_Scopes.back();
		element.Layer = m_Scopes.empty() ? 0 : m_Elements[m_Scopes.back()].Layer;
		element.Kind = kind;
		element.Look = style;
		element.Content = std::string(content);
		m_Elements.push_back(std::move(element));
		return static_cast<std::uint32_t>(m_Elements.size() - 1);
	}

	Interaction UiContext::Interact(std::uint64_t id)
	{
		m_NextOrder.push_back(id);
		Interaction result;
		result.Hovered = m_Hovered == id;
		result.Pressed = m_Active == id;
		result.Clicked = m_Activated == id;
		result.Focused = m_Focused == id;
		return result;
	}

	std::string UiContext::Localize(const UiText& text) const
	{
		// No string tables yet (AA2-MEDIA-06): the key, with {n} replaced by argument n.
		std::string result;
		const auto key = text.Key;
		for (std::size_t index = 0; index < key.size(); ++index)
		{
			if (key[index] == '{')
			{
				const auto close = key.find('}', index);
				std::size_t argument = 0;
				const auto digits = close == std::string_view::npos ? std::string_view{} : key.substr(index + 1, close - index - 1);
				const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), argument);
				if (!digits.empty() && parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() &&
					argument < text.Args.size())
				{
					result += text.Args[argument];
					index = close;
					continue;
				}
			}
			result += key[index];
		}
		return result;
	}

	std::string UiContext::Shown(std::string_view text) const
	{
		if (!m_Pseudo)
			return std::string(text);
		// Pseudo-localization (UIDesign.md, layer 1): accented letters and about 30% more length, in
		// brackets, so clipped, concatenated or untranslated text shows at once.
		static constexpr std::array<const char*, 26> lower{ "\xC3\xA1", "b", "\xC3\xA7", "d", "\xC3\xA9", "f", "g", "h",
			"\xC3\xAD", "j", "k", "\xC4\xBA", "m", "\xC3\xB1", "\xC3\xB3", "p", "q", "\xC5\x95", "\xC5\xA1", "t",
			"\xC3\xBA", "v", "\xC5\xB5", "x", "\xC3\xBD", "\xC5\xBE" };
		std::string result = "[";
		for (const char character : text)
		{
			if (character >= 'a' && character <= 'z')
				result += lower[static_cast<std::size_t>(character - 'a')];
			else if (character >= 'A' && character <= 'Z')
			{
				result += character;
				result += "\xCC\x81";
			}
			else
				result += character;
		}
		result.append(std::max<std::size_t>(1, text.size() * 3 / 10), '~');
		result += "]";
		return result;
	}

	Text::TextStyle UiContext::TextStyleOf(const Element& element, float wrapWidth) const
	{
		Text::TextStyle style;
		style.Size = element.Look.FontSize * m_Scale;
		style.LineHeight = element.Look.LineHeight;
		style.WrapWidth = element.Look.Wrap ? wrapWidth : 0.0f;
		style.Direction = m_RightToLeft ? Text::TextDirection::RightToLeft : Text::TextDirection::LeftToRight;
		style.Align = element.Look.TextAlign == TextAlignment::Center ? Text::TextAlignment::Center :
			element.Look.TextAlign == TextAlignment::End ? Text::TextAlignment::End : Text::TextAlignment::Start;
		return style;
	}

	Text::TextStyle UiContext::FieldStyleOf(const Style& look, bool number) const
	{
		Text::TextStyle style;
		style.Size = look.FontSize * m_Scale;
		style.LineHeight = look.LineHeight;
		style.Direction = m_RightToLeft && !number ? Text::TextDirection::RightToLeft : Text::TextDirection::LeftToRight;
		style.KeepTrailingSpaces = true;
		return style;
	}

	const UiContext::Target* UiContext::HitTarget(float x, float y, bool scrolling) const noexcept
	{
		// The last-declared target under the point on the top layer: pop-ups take the pointer from what is below.
		const auto top = TopLayer();
		const Target* hit = nullptr;
		for (const auto& target : m_Targets)
			if (target.Layer >= top && (scrolling ? target.Scrolls : target.Interactive) && Contains(target.Box, x, y) &&
				(!hit || target.Layer >= hit->Layer))
				hit = &target;
		return hit;
	}

	void UiContext::FilterInput(InputState& input) const
	{
		const auto strip = [&input](InputCode code)
		{
			EraseEvents(input, [code](const InputEvent& event)
			{
				return event.Code.Device == code.Device && event.Code.Value == code.Value &&
					event.Transition != InputTransition::Released;
			});
			if (code.Device == InputDevice::Mouse)
				input.MouseButtons[code.Value].Pressed = input.MouseButtons[code.Value].Down = false;
			else
				input.Keys[code.Value].Pressed = input.Keys[code.Value].Down = false;
		};
		const auto stripButtons = [&strip]
		{
			for (std::uint16_t button = 0; button < static_cast<std::uint16_t>(MouseButton::Count); ++button)
				strip({ InputDevice::Mouse, button });
		};
		// This runs before the next BeginFrame, so last frame's targets are still in place: the same set, and the
		// same layout, that BeginFrame's hover and focus will use. While a pop-up is open every press is the UI's:
		// inside it, or closing it.
		if (!m_Popups.empty() || m_BarDrag != 0)
			stripButtons();
		else if (input.HasCursorPosition && m_Scale > 0.0f)
		{
			const float x = static_cast<float>(input.CursorX) / m_Scale;
			const float y = static_cast<float>(input.CursorY) / m_Scale;
			if (HitTarget(x, y, false) || HitTarget(x, y, true))
				stripButtons();
		}
		if (input.HasCursorPosition && m_Scale > 0.0f &&
			HitTarget(static_cast<float>(input.CursorX) / m_Scale, static_cast<float>(input.CursorY) / m_Scale, true))
			input.ScrollX = input.ScrollY = 0.0f;
		if (!m_Popups.empty())
			strip(InputCode::FromKey(Key::Escape));
		const bool focusDeclared = m_Focused != 0 &&
			std::find(m_NextOrder.begin(), m_NextOrder.end(), m_Focused) != m_NextOrder.end();
		// A focused text field takes the whole keyboard and the typed text; the developer keys still work.
		if (focusDeclared && m_TextFields.contains(m_Focused))
		{
			EraseEvents(input, [](const InputEvent& event)
			{
				return event.Code.Device == InputDevice::Keyboard && event.Transition != InputTransition::Released &&
					!IsDeveloperKey(event.Code.GetKey());
			});
			for (std::size_t key = 0; key < input.Keys.size(); ++key)
				if (!IsDeveloperKey(static_cast<Key>(key)))
					input.Keys[key].Pressed = input.Keys[key].Down = false;
			input.Typed.clear();
			input.Composition = {};
			return;
		}
		if (focusDeclared)
			for (const Key key : { Key::Tab, Key::Enter, Key::Space, Key::NumpadEnter, Key::Up, Key::Down, Key::Left, Key::Right })
				strip(InputCode::FromKey(key));
	}

	void UiContext::BeginFrame(const InputState& raw, float width, float height, float scale)
	{
		++m_Frame;
		m_Input = &raw;
		m_Elements.clear();
		m_Scopes.clear();
		m_Order.swap(m_NextOrder);
		m_NextOrder.clear();
		m_Scale = scale > 0.0f ? scale : 1.0f;
		m_Width = width / m_Scale;
		m_Height = height / m_Scale;
		m_Activated = 0;
		m_Released = 0;
		// A pop-up not declared last frame closed, and every one opened from it.
		const auto gone = std::find_if(m_Popups.begin(), m_Popups.end(), [this](const Popup& popup)
		{
			return popup.Declared + 1 < m_Frame;
		});
		m_Popups.erase(gone, m_Popups.end());

		// Hover: the last-declared interactive element under the pointer on the top layer, from last frame's layout.
		m_Hovered = 0;
		m_WheelTarget = 0;
		m_Wheel = raw.ScrollY;
		if (raw.HasCursorPosition)
		{
			m_CursorX = static_cast<float>(raw.CursorX) / m_Scale;
			m_CursorY = static_cast<float>(raw.CursorY) / m_Scale;
			if (const auto* hit = HitTarget(m_CursorX, m_CursorY, false))
				m_Hovered = hit->Id;
			if (const auto* scroll = HitTarget(m_CursorX, m_CursorY, true))
				m_WheelTarget = scroll->Id;
		}
		const auto left = raw.GetMouseButtonState(MouseButton::Left);
		const auto right = raw.GetMouseButtonState(MouseButton::Right);
		// A press outside the top pop-up closes the pop-ups above the one it lands in, and does nothing else.
		bool consumed = false;
		if ((left.Pressed || right.Pressed) && !m_Popups.empty())
		{
			std::size_t keep = 0;
			for (std::size_t index = 0; index < m_Popups.size(); ++index)
			{
				const auto found = m_Cache.find(m_Popups[index].Id);
				if (raw.HasCursorPosition && found != m_Cache.end() && Contains({ found->second.X, found->second.Y,
					found->second.X + found->second.Width, found->second.Y + found->second.Height }, m_CursorX, m_CursorY))
					keep = index + 1;
			}
			if (keep < m_Popups.size())
			{
				m_Popups.resize(keep);
				consumed = true;
				m_Hovered = 0;
			}
		}
		// A press on a scroll box's bar drags it; a press on the track jumps the thumb to the pointer.
		if (left.Pressed && !consumed && m_WheelTarget != 0)
		{
			const auto& entry = m_Cache[m_WheelTarget];
			const float barX = m_RightToLeft ? entry.X + BarMargin : entry.X + entry.Width - BarMargin - BarWidth;
			if (m_CursorX >= barX - BarMargin && m_CursorX < barX + BarWidth + BarMargin && entry.Content > entry.View)
			{
				const float thumb = std::max(BarMinThumb, entry.View * entry.View / entry.Content);
				const float range = entry.Content - entry.View;
				const float thumbTop = entry.Y + (entry.Height - entry.View) * 0.5f + entry.Scroll / range * (entry.View - thumb);
				m_BarGrab = m_CursorY >= thumbTop && m_CursorY < thumbTop + thumb ? m_CursorY - thumbTop : thumb * 0.5f;
				m_BarDrag = m_WheelTarget;
				consumed = true;
				m_Hovered = 0;
			}
		}
		if (left.Pressed && !consumed && m_Hovered != 0)
			m_Active = m_Hovered;
		// The field edited last frame, and the event at which focus first moves away from it.
		const auto editing = m_EditId;
		const bool focusedOnEdit = editing != 0 && m_Focused == editing;
		std::optional<std::size_t> moved;
		const auto noteMove = [&](std::size_t event)
		{
			if (!moved && focusedOnEdit && m_Focused != editing)
				moved = event;
		};
		// A press focuses a text field; a press anywhere else leaves the focused one, keeping its value.
		if (left.Pressed && !consumed)
		{
			if (m_Hovered != 0 && m_TextFields.contains(m_Hovered))
				m_Focused = m_Hovered;
			else if (m_TextFields.contains(m_Focused))
				m_Focused = 0;
			const auto press = std::find_if(raw.Events.begin(), raw.Events.end(), [](const InputEvent& event)
			{
				return event.Code.Device == InputDevice::Mouse && event.Code.Value == static_cast<std::uint16_t>(MouseButton::Left) &&
					event.Transition == InputTransition::Pressed;
			});
			noteMove(static_cast<std::size_t>(press - raw.Events.begin()));
		}
		if (left.Released)
		{
			m_Released = m_Active;
			if (m_Active != 0 && m_Active == m_Hovered)
				m_Activated = m_Active;
			m_Active = 0;
			m_BarReleased = std::exchange(m_BarDrag, 0);
		}
		else
			m_BarReleased = 0;

		// Keyboard focus among last frame's interactive elements on the top layer.
		if (m_Focused != 0 && std::find(m_Order.begin(), m_Order.end(), m_Focused) == m_Order.end())
			m_Focused = 0;
		std::vector<std::uint64_t> topOrder;
		if (TopLayer() > 0)
			for (const auto& target : m_Targets)
				if (target.Interactive && target.Layer == TopLayer())
					topOrder.push_back(target.Id);
		const auto& order = TopLayer() > 0 ? topOrder : m_Order;
		const auto step = [this, &order](int direction)
		{
			if (order.empty())
				return;
			const auto current = std::find(order.begin(), order.end(), m_Focused);
			if (current == order.end())
			{
				m_Focused = direction > 0 ? order.front() : order.back();
				return;
			}
			const auto index = static_cast<std::ptrdiff_t>(current - order.begin());
			const auto count = static_cast<std::ptrdiff_t>(order.size());
			m_Focused = order[static_cast<std::size_t>((index + direction + count) % count)];
		};
		// From the events, in order, with the modifiers held at each one; held arrows repeat.
		for (std::size_t index = 0; index < raw.Events.size(); ++index)
		{
			const auto& event = raw.Events[index];
			if (event.Code.Device != InputDevice::Keyboard || event.Transition == InputTransition::Released)
				continue;
			const auto key = event.Code.GetKey();
			const bool repeated = event.Transition == InputTransition::Repeated;
			// A text field uses the arrows, Enter, Space and Esc itself; Tab still moves on.
			if (key != Key::Tab && m_TextFields.contains(m_Focused))
				continue;
			if (key == Key::Escape && !repeated && !m_Popups.empty())
				m_Popups.pop_back();
			else if (key == Key::Tab)
				step((event.Modifiers & Modifier::Shift) != Modifier::None ? -1 : 1);
			else if (key == Key::Down)
				step(1);
			else if (key == Key::Up)
				step(-1);
			else if (!repeated && m_Focused != 0 && (key == Key::Enter || key == Key::Space || key == Key::NumpadEnter))
				m_Activated = m_Focused;
			noteMove(index);
		}
		// Focus that moved without an event (Focus, or the field was not declared) leaves this frame's events to the new one.
		m_Leaving = editing != 0 && m_Focused != editing ? editing : 0;
		m_Handoff = moved.value_or(0);
		m_HandoffByEvent = moved.has_value();
		m_DropComposition = m_Leaving != 0 && raw.Composition.IsActive();
		// Its editor waits for its declaration, which may come after the newly focused field's.
		m_LeavingEdit.reset();
		if (m_Leaving != 0 && m_Edit)
		{
			m_LeavingEdit.emplace(std::move(*m_Edit));
			m_Edit.reset();
			m_EditId = 0;
		}
	}

	void UiContext::Begin(std::string_view id, const Style& style)
	{
		m_Scopes.push_back(Add(MakeId(id), ElementKind::Container, style, {}));
	}

	void UiContext::BeginKey(std::string_view id, std::uint64_t key, const Style& style)
	{
		m_Scopes.push_back(Add(MakeId(id, key), ElementKind::Container, style, {}));
	}

	void UiContext::End()
	{
		if (m_Scopes.empty())
			return;
		const auto kind = m_Elements[m_Scopes.back()].Kind;
		m_Scopes.pop_back();
		// A scroll box or list closes with its content node.
		if ((kind == ElementKind::ScrollContent || kind == ElementKind::ListContent) && !m_Scopes.empty())
			m_Scopes.pop_back();
	}

	void UiContext::Text(std::string_view id, std::string_view text, const Style& style)
	{
		Add(MakeId(id), ElementKind::Text, style, Shown(text));
	}

	Interaction UiContext::Button(std::string_view id, std::string_view label, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::Button, style, Shown(label));
		m_Elements[index].State = Interact(key);
		return m_Elements[index].State;
	}

	Interaction UiContext::Toggle(std::string_view id, std::string_view label, bool& value, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::Toggle, style, Shown(label));
		auto result = Interact(key);
		if (result.Clicked)
		{
			value = !value;
			result.Changed = result.Committed = true;
		}
		m_Elements[index].State = result;
		m_Elements[index].On = value;
		return result;
	}

	void UiContext::Image(std::string_view id, AssetRef<TextureAsset> texture, const Style& style)
	{
		const auto index = Add(MakeId(id), ElementKind::Image, style, {});
		if (texture.IsValid() && m_ResolveTexture)
			if (const auto element = m_ResolveTexture(texture.Id))
			{
				m_Elements[index].Texture = *element;
				m_Elements[index].HasTexture = true;
			}
	}

	void UiContext::BeginScrollArea(std::uint64_t key, ElementKind kind, ElementKind contentKind, const Style& style,
		float contentHeight)
	{
		// The outer box keeps the size, look and margin; the content node inside it takes the flow, gap and padding,
		// keeps its natural height and moves by the scroll.
		Style outer = style;
		outer.Direction = Flow::Column;
		outer.Justify = Place::Start;
		outer.Align = Place::Stretch;
		outer.Gap = 0.0f;
		outer.Padding = {};
		const auto index = Add(key, kind, outer, {});
		auto& entry = m_Cache[key];
		const float range = std::max(0.0f, entry.Content - entry.View);
		float scroll = entry.Scroll;
		if (m_WheelTarget == key)
			scroll -= m_Wheel * WheelStep;
		if (((m_BarDrag == key && m_Input && m_Input->GetMouseButtonState(MouseButton::Left).Down) || m_BarReleased == key) &&
			range > 0.0f)
		{
			const float thumb = std::max(BarMinThumb, entry.View * entry.View / entry.Content);
			const float top = entry.Y + (entry.Height - entry.View) * 0.5f;
			scroll = (m_CursorY - m_BarGrab - top) / std::max(1.0f, entry.View - thumb) * range;
		}
		scroll = std::clamp(scroll, 0.0f, range);
		entry.Scroll = scroll;
		m_Elements[index].Scroll = scroll;
		m_Scopes.push_back(index);
		Style inner;
		inner.Direction = style.Direction;
		inner.Justify = style.Justify;
		inner.Align = style.Align;
		inner.Gap = style.Gap;
		inner.Padding = style.Padding;
		inner.Shrink = 0.0f;
		inner.Height = contentHeight;
		const auto contentId = (key ^ 0xC3A5C85C97CB3127ull) * 1099511628211ull;
		m_Scopes.push_back(Add(contentId == 0 ? 1 : contentId, contentKind, inner, {}));
	}

	void UiContext::BeginScroll(std::string_view id, const Style& style)
	{
		BeginScrollArea(MakeId(id), ElementKind::Scroll, ElementKind::ScrollContent, style, Auto);
	}

	ListRange UiContext::BeginList(std::string_view id, std::size_t count, float rowHeight, const Style& style)
	{
		rowHeight = std::max(1.0f, rowHeight);
		const auto key = MakeId(id);
		// Rows are placed by index, inside the padding, so the content's height is known before any row is declared.
		BeginScrollArea(key, ElementKind::List, ElementKind::ListContent, style,
			static_cast<float>(count) * rowHeight + style.Padding.Top + style.Padding.Bottom);
		auto& content = m_Elements[m_Scopes.back()];
		content.Fraction = rowHeight;
		const auto& entry = m_Cache[key];
		// Before the first layout the window's height stands in for the view's.
		const float view = entry.View > 0.0f ? entry.View : m_Height;
		const float scroll = std::max(0.0f, entry.Scroll - style.Padding.Top);
		// One row more on each side, so a row entering the view is already laid out.
		const auto first = static_cast<std::size_t>(std::max(0.0f, std::floor(scroll / rowHeight) - 1.0f));
		const auto end = static_cast<std::size_t>(std::max(0.0f, std::ceil((scroll + view) / rowHeight) + 1.0f));
		return { std::min(first, count), std::min(end, count) };
	}

	void UiContext::BeginRow(std::size_t index, const Style& style)
	{
		const bool inList = !m_Scopes.empty() && m_Elements[m_Scopes.back()].Kind == ElementKind::ListContent;
		const float rowHeight = inList ? m_Elements[m_Scopes.back()].Fraction : 0.0f;
		const auto& padding = inList ? m_Elements[m_Scopes.back()].Look.Padding : Edges{};
		Style row = style;
		if (inList)
		{
			row.Absolute = true;
			row.Start = padding.Start;
			row.End = padding.End;
			row.Top = padding.Top + static_cast<float>(index) * rowHeight;
			row.Bottom = Auto;
			row.Width = Auto;
			row.Height = rowHeight;
		}
		m_Scopes.push_back(Add(MakeId("Row", static_cast<std::uint64_t>(index) + 1), ElementKind::Row, row, {}));
	}

	void UiContext::OpenPopupAt(std::uint64_t key)
	{
		// The layer it opens on: above the pop-up being declared, which closes those above it.
		std::size_t layer = 0;
		if (!m_Scopes.empty())
			layer = m_Elements[m_Scopes.back()].Layer;
		const auto open = std::find_if(m_Popups.begin(), m_Popups.end(), [key](const Popup& popup) { return popup.Id == key; });
		if (open != m_Popups.end())
			return;
		m_Popups.resize(std::min(m_Popups.size(), layer));
		// Next to the element declared just before, where it was laid out last frame; else at the pointer.
		Rect anchor{ m_CursorX, m_CursorY, m_CursorX, m_CursorY };
		if (!m_Elements.empty())
			if (const auto found = m_Cache.find(m_Elements.back().Id); found != m_Cache.end())
				anchor = { found->second.X, found->second.Y, found->second.X + found->second.Width,
					found->second.Y + found->second.Height };
		m_Popups.push_back({ key, anchor, m_Frame });
	}

	void UiContext::OpenPopup(std::string_view id)
	{
		OpenPopupAt(MakeId(id));
	}

	bool UiContext::BeginPopupAt(std::uint64_t key, const Style& style)
	{
		const auto open = std::find_if(m_Popups.begin(), m_Popups.end(), [key](const Popup& popup) { return popup.Id == key; });
		if (open == m_Popups.end())
			return false;
		open->Declared = m_Frame;
		// Below the anchor, at its start edge; Layout moves it above when there is no room below.
		Style look = style;
		look.Absolute = true;
		look.Start = m_RightToLeft ? m_Width - open->Anchor[2] : open->Anchor[0];
		look.Top = open->Anchor[3];
		look.End = Auto;
		look.Bottom = Auto;
		const auto index = Add(key, ElementKind::Popup, look, {});
		auto& element = m_Elements[index];
		element.Parent = NoParent;
		element.Layer = static_cast<std::uint8_t>(open - m_Popups.begin() + 1);
		element.AnchorTop = open->Anchor[1];
		element.AnchorBottom = open->Anchor[3];
		m_Scopes.push_back(index);
		return true;
	}

	bool UiContext::BeginPopup(std::string_view id, const Style& style)
	{
		return BeginPopupAt(MakeId(id), style);
	}

	void UiContext::ClosePopup()
	{
		// The innermost pop-up being declared, and every one opened from it.
		for (auto scope = m_Scopes.rbegin(); scope != m_Scopes.rend(); ++scope)
			if (m_Elements[*scope].Kind == ElementKind::Popup)
			{
				const auto id = m_Elements[*scope].Id;
				const auto open = std::find_if(m_Popups.begin(), m_Popups.end(), [id](const Popup& popup) { return popup.Id == id; });
				m_Popups.erase(open, m_Popups.end());
				return;
			}
	}

	void UiContext::Focus(std::string_view id)
	{
		m_FocusRequest = MakeId(id);
	}

	bool UiContext::IsCapturingInput() const noexcept
	{
		return m_Focused != 0 || m_Hovered != 0 || m_Active != 0 || !m_Popups.empty() || m_BarDrag != 0;
	}

	CursorShape UiContext::GetCursorShape() const noexcept
	{
		if (m_Hovered == 0)
			return CursorShape::Arrow;
		if (m_TextFields.contains(m_Hovered))
			return CursorShape::Text;
		const auto target = std::find_if(m_Targets.begin(), m_Targets.end(), [this](const Target& t) { return t.Id == m_Hovered; });
		return target != m_Targets.end() && target->Drags ? CursorShape::ResizeHorizontal : CursorShape::Arrow;
	}

	void UiContext::Layout()
	{
		if (m_Elements.empty())
			return;
		// One Yoga tree per frame from the element list (UIDesign.md section 3). Lists declare only the rows in view,
		// so an editor screen stays at a few hundred nodes.
		YGConfigRef config = YGConfigNew();
		YGConfigSetPointScaleFactor(config, m_Scale);
		std::vector<YGNodeRef> nodes(m_Elements.size());
		std::vector<MeasureContext> measures(m_Elements.size());
		YGNodeRef root = YGNodeNewWithConfig(config);
		YGNodeStyleSetWidth(root, m_Width);
		YGNodeStyleSetHeight(root, m_Height);
		for (std::size_t index = 0; index < m_Elements.size(); ++index)
		{
			auto& element = m_Elements[index];
			YGNodeRef node = YGNodeNewWithConfig(config);
			nodes[index] = node;
			Apply(node, element.Look);
			switch (element.Kind)
			{
			case ElementKind::TextField:
			case ElementKind::DragNumber:
			case ElementKind::Slider:
			case ElementKind::Dropdown:
			{
				// One line of the field's font, as wide as the layout makes it.
				auto& measure = measures[index];
				measure.Text = &m_Text;
				measure.Style = FieldStyleOf(element.Look);
				measure.Scale = m_Scale;
				measure.Field = true;
				YGNodeSetContext(node, &measure);
				YGNodeSetMeasureFunc(node, &MeasureText);
				break;
			}
			case ElementKind::Text:
			case ElementKind::Button:
			case ElementKind::Toggle:
			{
				auto& measure = measures[index];
				measure.Text = &m_Text;
				measure.Content = &element.Content;
				measure.Style = TextStyleOf(element, element.Look.Wrap ? 1.0f : 0.0f);
				measure.Scale = m_Scale;
				measure.Extra = element.Kind == ElementKind::Toggle ? element.Look.FontSize * (ToggleBox + ToggleGap) : 0.0f;
				YGNodeSetContext(node, &measure);
				YGNodeSetMeasureFunc(node, &MeasureText);
				break;
			}
			case ElementKind::Scroll:
			case ElementKind::List:
				// A growing scroll box shares the space left (CSS's flex: 1) instead of claiming its content's height;
				// one that does not grow takes its content's height up to its maximum.
				YGNodeStyleSetOverflow(node, YGOverflowScroll);
				if (element.Look.Grow > 0.0f && !Set(element.Look.Height))
					YGNodeStyleSetFlexBasis(node, 0.0f);
				break;
			default:
				break;
			}
			YGNodeRef parent = element.Parent == NoParent ? root : nodes[element.Parent];
			YGNodeInsertChild(parent, node, YGNodeGetChildCount(parent));
		}
		YGNodeCalculateLayout(root, m_Width, m_Height, m_RightToLeft ? YGDirectionRTL : YGDirectionLTR);
		const Rect window{ 0.0f, 0.0f, m_Width, m_Height };
		for (std::size_t index = 0; index < m_Elements.size(); ++index)
		{
			auto& element = m_Elements[index];
			const auto* parent = element.Parent == NoParent ? nullptr : &m_Elements[element.Parent];
			element.X = (parent ? parent->X : 0.0f) + YGNodeLayoutGetLeft(nodes[index]);
			element.Y = (parent ? parent->Y : 0.0f) + YGNodeLayoutGetTop(nodes[index]);
			element.Width = YGNodeLayoutGetWidth(nodes[index]);
			element.Height = YGNodeLayoutGetHeight(nodes[index]);
			// A scroll box's content moves by its scroll, and its children with it.
			if (element.Kind == ElementKind::ScrollContent || element.Kind == ElementKind::ListContent)
				element.Y -= parent ? parent->Scroll : 0.0f;
			// A pop-up stays inside the window, above its anchor when there is no room below.
			if (element.Kind == ElementKind::Popup)
			{
				if (element.Y + element.Height > m_Height && element.AnchorTop - element.Height >= 0.0f)
					element.Y = element.AnchorTop - element.Height;
				element.Y = std::clamp(element.Y, 0.0f, std::max(0.0f, m_Height - element.Height));
				element.X = std::clamp(element.X, 0.0f, std::max(0.0f, m_Width - element.Width));
			}
			// The clip: the parent's, inside a scroll box's border. Pop-ups clip only to the window.
			if (!parent)
				element.Clip = window;
			else if (parent->Kind == ElementKind::Scroll || parent->Kind == ElementKind::List)
			{
				const float border = parent->Look.BorderWidth;
				element.Clip = Intersect(parent->Clip, { parent->X + border, parent->Y + border,
					parent->X + parent->Width - border, parent->Y + parent->Height - border });
			}
			else
				element.Clip = parent->Clip;
		}
		YGNodeFreeRecursive(root);
		YGConfigFree(config);
	}

	void UiContext::Draw(std::vector<OverlayQuad>& out)
	{
		std::array<float, 4> clip{};
		const auto box = [&](float x, float y, float width, float height, const Color& fill, const Color& border,
			float borderWidth, float radius)
		{
			if (fill.A <= 0.0f && (border.A <= 0.0f || borderWidth <= 0.0f))
				return;
			OverlayQuad quad;
			quad.Rect[0] = x * m_Scale;
			quad.Rect[1] = y * m_Scale;
			quad.Rect[2] = width * m_Scale;
			quad.Rect[3] = height * m_Scale;
			const auto linear = Linear(fill);
			std::copy(linear.begin(), linear.end(), quad.Color);
			const auto edge = Linear(border);
			std::copy(edge.begin(), edge.end(), quad.BorderColor);
			quad.BorderWidth = borderWidth * m_Scale;
			quad.CornerRadius = radius * m_Scale;
			std::copy(clip.begin(), clip.end(), quad.Clip);
			out.push_back(quad);
		};
		// Each layer above the one before; scroll bars above their layer's content.
		std::uint8_t layers = 0;
		for (const auto& element : m_Elements)
			layers = std::max(layers, element.Layer);
		std::vector<OverlayQuad> bars;
		for (std::uint8_t layer = 0; layer <= layers; ++layer)
		{
			bars.clear();
			for (const auto& element : m_Elements)
			{
				if (element.Layer != layer)
					continue;
				const Rect bounds = Intersect(element.Clip, { element.X, element.Y, element.X + element.Width,
					element.Y + element.Height });
				if (IsEmpty(bounds))
					continue;
				clip = { std::floor(element.Clip[0] * m_Scale), std::floor(element.Clip[1] * m_Scale),
					std::ceil(element.Clip[2] * m_Scale), std::ceil(element.Clip[3] * m_Scale) };
				const auto& look = element.Look;
				const bool widget = element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle ||
					element.Kind == ElementKind::DragNumber || element.Kind == ElementKind::Slider ||
					element.Kind == ElementKind::Dropdown;
				Color fill = look.Background;
				Color border = look.BorderColor;
				float borderWidth = look.BorderWidth;
				if (widget && !element.Editing)
				{
					if (element.State.Pressed)
						fill = Shade(fill, -0.15f);
					else if (element.State.Hovered)
						fill = Shade(fill, 0.12f);
				}
				if ((widget || element.Kind == ElementKind::TextField) && element.State.Focused)
				{
					// The focus ring: the accent color on a bordered element, whose own border cannot show focus, or a
					// light outline on one without a border.
					border = border.A > 0.0f ? look.AccentColor : Color{ 1.0f, 1.0f, 1.0f, 0.9f };
					borderWidth = std::max(borderWidth, 2.0f);
				}
				box(element.X, element.Y, element.Width, element.Height, fill, border, borderWidth, look.CornerRadius);
				// The content box inside the border and padding, as Yoga laid it out: the start padding is on the right
				// from right to left.
				const float inset = look.BorderWidth;
				const float contentX = element.X + inset + (m_RightToLeft ? look.Padding.End : look.Padding.Start);
				const float contentY = element.Y + inset + look.Padding.Top;
				const float contentWidth = std::max(0.0f, element.Width - 2.0f * inset - look.Padding.Start - look.Padding.End);
				const float contentHeight = std::max(0.0f, element.Height - 2.0f * inset - look.Padding.Top - look.Padding.Bottom);
				switch (element.Kind)
				{
				case ElementKind::Image:
					if (element.HasTexture)
					{
						// Inside the border, so an image never paints over its own border.
						OverlayQuad quad;
						quad.Rect[0] = contentX * m_Scale;
						quad.Rect[1] = contentY * m_Scale;
						quad.Rect[2] = contentWidth * m_Scale;
						quad.Rect[3] = contentHeight * m_Scale;
						quad.Uv[2] = quad.Uv[3] = 1.0f;
						const auto tint = Linear(look.TextColor);
						std::copy(tint.begin(), tint.end(), quad.Color);
						quad.Texture = element.Texture;
						quad.Flags = OverlayFlags::Image;
						quad.CornerRadius = look.CornerRadius * m_Scale;
						std::copy(clip.begin(), clip.end(), quad.Clip);
						out.push_back(quad);
					}
					continue;
				case ElementKind::TextField:
					DrawField(element, contentX, contentY, contentWidth, contentHeight, clip, out);
					continue;
				case ElementKind::DragNumber:
					if (element.Editing)
					{
						DrawField(element, contentX, contentY, contentWidth, contentHeight, clip, out);
						continue;
					}
					break;
				case ElementKind::Slider:
				{
					// The filled part from the start edge, inside the border.
					const float filled = (element.Width - 2.0f * inset) * std::clamp(element.Fraction, 0.0f, 1.0f);
					const float fillX = m_RightToLeft ? element.X + element.Width - inset - filled : element.X + inset;
					Color accent = look.AccentColor;
					if (element.State.Pressed || element.State.Hovered)
						accent = Shade(accent, 0.12f);
					box(fillX, element.Y + inset, filled, element.Height - 2.0f * inset, accent, {}, 0.0f,
						std::max(0.0f, look.CornerRadius - inset));
					break;
				}
				case ElementKind::Dropdown:
				{
					// A small downward triangle at the end edge, in steps of shrinking width.
					const float size = look.FontSize * 0.5f;
					const float arrowX = m_RightToLeft ? contentX : contentX + contentWidth - size;
					const float arrowY = contentY + (contentHeight - size * 0.5f) * 0.5f;
					const int rows = std::max(2, static_cast<int>(std::round(size * 0.5f * m_Scale)));
					const float rowHeight = size * 0.5f / static_cast<float>(rows);
					for (int row = 0; row < rows; ++row)
					{
						const float width = size * (1.0f - static_cast<float>(row) / static_cast<float>(rows));
						box(arrowX + (size - width) * 0.5f, arrowY + rowHeight * static_cast<float>(row), width, rowHeight,
							look.TextColor, {}, 0.0f, 0.0f);
					}
					break;
				}
				case ElementKind::Scroll:
				case ElementKind::List:
				{
					const auto found = m_Cache.find(element.Id);
					if (found == m_Cache.end() || found->second.Content <= found->second.View + 0.5f)
						break;
					const auto& entry = found->second;
					const float view = element.Height - 2.0f * inset;
					const float range = entry.Content - view;
					const float thumb = std::max(BarMinThumb, view * view / entry.Content);
					const float top = element.Y + inset + (range > 0.0f ? element.Scroll / range : 0.0f) * (view - thumb);
					const float barX = m_RightToLeft ? element.X + inset + BarMargin : element.X + element.Width - inset - BarMargin - BarWidth;
					Color thumbColor = look.AccentColor;
					thumbColor.A *= m_BarDrag == element.Id ? 0.9f : 0.55f;
					const auto before = out.size();
					box(barX, top, BarWidth, thumb, thumbColor, {}, 0.0f, BarWidth * 0.5f);
					bars.insert(bars.end(), out.begin() + static_cast<std::ptrdiff_t>(before), out.end());
					out.resize(before);
					break;
				}
				default:
					break;
				}
				if (element.Content.empty() && element.Kind != ElementKind::Toggle)
					continue;
				if (element.Kind == ElementKind::Text || element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle)
				{
					float left = contentX;
					const float top = contentY;
					float width = contentWidth;
					const float height = contentHeight;
					if (element.Kind == ElementKind::Toggle)
					{
						// The box at the start edge, then the label.
						const float side = look.FontSize * ToggleBox;
						const float boxX = m_RightToLeft ? left + width - side : left;
						const float boxY = top + (height - side) * 0.5f;
						box(boxX, boxY, side, side, element.On ? look.TextColor : Color{ 0, 0, 0, 0 }, look.TextColor,
							std::max(1.5f, side * 0.1f), side * 0.2f);
						const float used = look.FontSize * (ToggleBox + ToggleGap);
						width = std::max(0.0f, width - used);
						if (!m_RightToLeft)
							left += used;
					}
					const auto style = TextStyleOf(element, width * m_Scale);
					const auto& block = m_Text.Layout(element.Content, style);
					float x = left;
					if (!look.Wrap)
					{
						const float slack = width - block.Width / m_Scale;
						const bool end = (look.TextAlign == TextAlignment::End) != m_RightToLeft;
						if (look.TextAlign == TextAlignment::Center)
							x += slack * 0.5f;
						else if (end)
							x += slack;
					}
					// Buttons and toggles center their label vertically; text starts at the top.
					const float y = element.Kind == ElementKind::Text ? top : top + (height - block.Height / m_Scale) * 0.5f;
					m_Text.AppendQuads(block, std::round(x * m_Scale), std::round(y * m_Scale), Linear(look.TextColor), clip, out);
				}
				else if (element.Kind == ElementKind::DragNumber || element.Kind == ElementKind::Slider ||
					element.Kind == ElementKind::Dropdown)
				{
					// One line: numbers centered, a dropdown's choice at the start edge before its arrow.
					const auto style = FieldStyleOf(look, element.Kind != ElementKind::Dropdown);
					const auto& block = m_Text.Layout(element.Content, style);
					const float textWidth = block.Width / m_Scale;
					float x = contentX + (contentWidth - textWidth) * 0.5f;
					if (element.Kind == ElementKind::Dropdown)
						x = m_RightToLeft ? contentX + contentWidth - textWidth : contentX;
					const float y = contentY + (contentHeight - block.Height / m_Scale) * 0.5f;
					auto textClip = clip;
					textClip[0] = std::max(textClip[0], std::floor(contentX * m_Scale));
					textClip[2] = std::min(textClip[2], std::ceil((contentX + contentWidth) * m_Scale));
					m_Text.AppendQuads(block, std::round(x * m_Scale), std::round(y * m_Scale), Linear(look.TextColor), textClip, out);
				}
			}
			out.insert(out.end(), bars.begin(), bars.end());
		}
	}

	void UiContext::DrawField(const Element& element, float x, float y, float width, float height,
		const std::array<float, 4>& outerClip, std::vector<OverlayQuad>& out)
	{
		const auto& look = element.Look;
		const bool number = element.Kind == ElementKind::DragNumber;
		const auto& block = m_Text.Layout(element.Content, FieldStyleOf(look, number));
		const float textWidth = block.Width / m_Scale;
		const auto place = Text::CaretAt(block, element.Caret);
		// Text that fits sits at the start edge; longer text scrolls so the caret stays inside.
		float textX = m_RightToLeft && !number ? x + width - textWidth : x;
		if (element.Editing && m_Edit && textWidth > width)
		{
			auto& scroll = m_Edit->Scroll;
			const float caretX = place.X / m_Scale;
			scroll = std::min(std::max(scroll, caretX - width + 1.0f), caretX);
			scroll = std::clamp(scroll, 0.0f, textWidth - width + 1.0f);
			textX = x - scroll;
		}
		else if (m_Edit && element.Editing)
			m_Edit->Scroll = 0.0f;
		const float textY = y + (height - block.Height / m_Scale) * 0.5f;
		auto& entry = m_Cache[element.Id];
		entry.TextX = textX;
		entry.TextY = textY;
		const std::array<float, 4> clip{ std::max(outerClip[0], std::floor(x * m_Scale)),
			std::max(outerClip[1], std::floor(y * m_Scale)), std::min(outerClip[2], std::ceil((x + width) * m_Scale)),
			std::min(outerClip[3], std::ceil((y + height) * m_Scale)) };
		const float originX = std::round(textX * m_Scale);
		const float originY = std::round(textY * m_Scale);
		const auto solid = [&](float left, float top, float w, float h, const Color& color)
		{
			OverlayQuad quad;
			quad.Rect[0] = left;
			quad.Rect[1] = top;
			quad.Rect[2] = w;
			quad.Rect[3] = h;
			const auto linear = Linear(color);
			std::copy(linear.begin(), linear.end(), quad.Color);
			std::copy(clip.begin(), clip.end(), quad.Clip);
			out.push_back(quad);
		};
		std::vector<std::array<float, 4>> rects;
		if (element.Editing && element.Caret != element.Anchor)
		{
			Text::SelectionRects(block, element.Caret, element.Anchor, rects);
			Color selection = look.AccentColor;
			selection.A *= 0.45f;
			for (const auto& rect : rects)
				solid(originX + rect[0], originY + rect[1], rect[2], rect[3], selection);
		}
		m_Text.AppendQuads(block, originX, originY, Linear(look.TextColor), clip, out);
		if (!element.Editing)
			return;
		// The composition is underlined; the part the IME converts now, more heavily.
		const float thin = std::max(1.0f, std::round(m_Scale));
		const auto underline = [&](std::uint32_t start, std::uint32_t end, float thickness)
		{
			rects.clear();
			Text::SelectionRects(block, start, end, rects);
			for (const auto& rect : rects)
				solid(originX + rect[0], originY + rect[1] + rect[3] - thickness - thin, rect[2], thickness, look.TextColor);
		};
		if (element.CompositionEnd > element.CompositionStart)
		{
			underline(element.CompositionStart, element.CompositionEnd, thin);
			if (element.TargetEnd > element.TargetStart)
				underline(element.TargetStart, element.TargetEnd, 2.0f * thin);
		}
		const float caretWidth = std::max(1.0f, std::round(1.5f * m_Scale));
		const float caretX = originX + std::round(place.X) - std::floor(caretWidth * 0.5f);
		const auto elapsed = std::chrono::steady_clock::now() - m_BlinkStart;
		if (elapsed % BlinkPeriod < BlinkPeriod / 2)
			solid(caretX, originY + place.Top, caretWidth, place.Height, look.TextColor);
		m_TextArea = TextInputArea{ static_cast<std::int32_t>(caretX), static_cast<std::int32_t>(originY + place.Top),
			static_cast<std::int32_t>(caretWidth), static_cast<std::int32_t>(std::ceil(place.Height)) };
	}

	void UiContext::EndFrame(std::vector<OverlayQuad>& out)
	{
		// Scopes left open by the caller close here, so a missing End never carries into the next frame.
		m_Scopes.clear();
		Layout();
		m_TextFields.clear();
		m_Targets.clear();
		for (std::size_t index = 0; index < m_Elements.size(); ++index)
		{
			const auto& element = m_Elements[index];
			auto& entry = m_Cache[element.Id];
			entry.X = element.X;
			entry.Y = element.Y;
			entry.Width = element.Width;
			entry.Height = element.Height;
			entry.LastFrame = m_Frame;
			const bool typing = element.Kind == ElementKind::DragNumber && m_Typing == element.Id;
			if (element.Kind == ElementKind::TextField || typing)
				m_TextFields.insert(element.Id);
			bool scrolls = false;
			if ((element.Kind == ElementKind::Scroll || element.Kind == ElementKind::List) && index + 1 < m_Elements.size())
			{
				// The content node follows its box; the scroll stays inside what there is to see.
				entry.View = std::max(0.0f, element.Height - 2.0f * element.Look.BorderWidth);
				entry.Content = m_Elements[index + 1].Height;
				entry.Scroll = std::clamp(entry.Scroll, 0.0f, std::max(0.0f, entry.Content - entry.View));
				scrolls = entry.Content > entry.View + 0.5f;
			}
			const bool interactive = element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle ||
				element.Kind == ElementKind::TextField || element.Kind == ElementKind::DragNumber ||
				element.Kind == ElementKind::Slider || element.Kind == ElementKind::Dropdown;
			if (!interactive && !scrolls)
				continue;
			const Rect box = Intersect(element.Clip, { element.X, element.Y, element.X + element.Width, element.Y + element.Height });
			if (!IsEmpty(box))
				m_Targets.push_back({ element.Id, box, element.Layer, interactive, scrolls,
					element.Kind == ElementKind::DragNumber && !typing });
		}
		// A focused field that was not declared this frame ends its edit.
		if (m_Edit && m_Focused != m_EditId)
		{
			m_Edit.reset();
			m_EditId = 0;
		}
		if (m_Typing != 0 && m_EditId != m_Typing)
			m_Typing = 0;
		m_LeavingEdit.reset();
		m_TextArea.reset();
		m_Input = nullptr;
		if (m_FocusRequest != 0)
		{
			m_Focused = m_FocusRequest;
			m_FocusRequest = 0;
		}
		std::erase_if(m_Cache, [this](const auto& entry) { return m_Frame - entry.second.LastFrame > KeepFrames; });
		Draw(out);
	}
}
