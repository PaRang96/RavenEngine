#include "UI/UiContext.hpp"

#include "Raven/Assets/AssetRecord.hpp"

#include <yoga/Yoga.h>

#include <algorithm>
#include <charconv>
#include <array>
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
			YGNodeStyleSetPadding(node, YGEdgeStart, style.Padding.Left);
			YGNodeStyleSetPadding(node, YGEdgeTop, style.Padding.Top);
			YGNodeStyleSetPadding(node, YGEdgeEnd, style.Padding.Right);
			YGNodeStyleSetPadding(node, YGEdgeBottom, style.Padding.Bottom);
			YGNodeStyleSetMargin(node, YGEdgeStart, style.Margin.Left);
			YGNodeStyleSetMargin(node, YGEdgeTop, style.Margin.Top);
			YGNodeStyleSetMargin(node, YGEdgeEnd, style.Margin.Right);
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

	Text::TextStyle UiContext::FieldStyleOf(const Style& look) const
	{
		Text::TextStyle style;
		style.Size = look.FontSize * m_Scale;
		style.LineHeight = look.LineHeight;
		style.Direction = m_RightToLeft ? Text::TextDirection::RightToLeft : Text::TextDirection::LeftToRight;
		style.KeepTrailingSpaces = true;
		return style;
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
		// This runs before the next BeginFrame, so last frame's elements are still in m_NextOrder:
		// the same set, and the same layout, that BeginFrame's hover and focus will use.
		if (input.HasCursorPosition && m_Scale > 0.0f)
		{
			const float x = static_cast<float>(input.CursorX) / m_Scale;
			const float y = static_cast<float>(input.CursorY) / m_Scale;
			for (const auto id : m_NextOrder)
			{
				const auto found = m_Cache.find(id);
				if (found != m_Cache.end() && x >= found->second.X && y >= found->second.Y &&
					x < found->second.X + found->second.Width && y < found->second.Y + found->second.Height)
				{
					for (std::uint16_t button = 0; button < static_cast<std::uint16_t>(MouseButton::Count); ++button)
						strip({ InputDevice::Mouse, button });
					break;
				}
			}
		}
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

		// Hover: the last-declared interactive element under the pointer, from last frame's layout.
		m_Hovered = 0;
		if (raw.HasCursorPosition)
		{
			m_CursorX = static_cast<float>(raw.CursorX) / m_Scale;
			m_CursorY = static_cast<float>(raw.CursorY) / m_Scale;
			for (const auto id : m_Order)
			{
				const auto found = m_Cache.find(id);
				if (found != m_Cache.end() && m_CursorX >= found->second.X && m_CursorY >= found->second.Y &&
					m_CursorX < found->second.X + found->second.Width && m_CursorY < found->second.Y + found->second.Height)
					m_Hovered = id;
			}
		}
		const auto left = raw.GetMouseButtonState(MouseButton::Left);
		if (left.Pressed && m_Hovered != 0)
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
		if (left.Pressed)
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
			if (m_Active != 0 && m_Active == m_Hovered)
				m_Activated = m_Active;
			m_Active = 0;
		}

		// Keyboard focus among last frame's interactive elements.
		if (m_Focused != 0 && std::find(m_Order.begin(), m_Order.end(), m_Focused) == m_Order.end())
			m_Focused = 0;
		const auto step = [this](int direction)
		{
			if (m_Order.empty())
				return;
			const auto current = std::find(m_Order.begin(), m_Order.end(), m_Focused);
			if (current == m_Order.end())
			{
				m_Focused = direction > 0 ? m_Order.front() : m_Order.back();
				return;
			}
			const auto index = static_cast<std::ptrdiff_t>(current - m_Order.begin());
			const auto count = static_cast<std::ptrdiff_t>(m_Order.size());
			m_Focused = m_Order[static_cast<std::size_t>((index + direction + count) % count)];
		};
		// From the events, in order, with the modifiers held at each one; held arrows repeat.
		for (std::size_t index = 0; index < raw.Events.size(); ++index)
		{
			const auto& event = raw.Events[index];
			if (event.Code.Device != InputDevice::Keyboard || event.Transition == InputTransition::Released)
				continue;
			const auto key = event.Code.GetKey();
			const bool repeated = event.Transition == InputTransition::Repeated;
			// A text field uses the arrows, Enter and Space itself; Tab still moves on.
			if (key != Key::Tab && m_TextFields.contains(m_Focused))
				continue;
			if (key == Key::Tab)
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
		if (!m_Scopes.empty())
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
			value = !value;
		m_Elements[index].State = result;
		m_Elements[index].On = value;
		return result;
	}

	Interaction UiContext::TextField(std::string_view id, std::string& value, const Style& style)
	{
		const auto key = MakeId(id);
		const auto index = Add(key, ElementKind::TextField, style, {});
		auto result = Interact(key);
		const auto fieldStyle = FieldStyleOf(style);
		const auto layout = [this, &fieldStyle](std::string_view text) -> const Text::TextBlock&
		{
			return m_Text.Layout(text, fieldStyle);
		};
		if (m_Focused != key || !m_Input)
		{
			// Focus moved on this frame: the keys and text typed before the move, and the composition shown, stay.
			if (m_Leaving == key && m_LeavingEdit && m_Input)
			{
				auto& edit = *m_LeavingEdit;
				edit.Sync(value);
				const auto end = m_HandoffByEvent ? edit.Apply(*m_Input, layout, m_RightToLeft, { 0, m_Handoff, true })
					: TextEditEnd::None;
				if (end == TextEditEnd::None && m_Input->Composition.IsActive())
					edit.Commit(m_Input->Composition.Text);
				value = edit.GetValue();
				m_LeavingEdit.reset();
			}
			if (m_EditId == key)
			{
				m_Edit.reset();
				m_EditId = 0;
			}
			m_Elements[index].Content = value;
			m_Elements[index].State = result;
			return result;
		}
		const auto now = std::chrono::steady_clock::now();
		if (!m_Edit || m_EditId != key)
		{
			m_Edit.emplace(m_Text, value);
			m_EditId = key;
			m_BlinkStart = now;
		}
		else
			m_Edit->Sync(value);
		auto& edit = *m_Edit;
		const auto caret = edit.GetCaret();
		const auto anchor = edit.GetAnchor();
		const auto before = edit.GetValue();
		const auto& input = *m_Input;
		// Taking focus from another field this frame: only the events after the move are this field's, and the
		// composition is the other field's.
		const TextEditSpan span{ m_Leaving != 0 && m_HandoffByEvent ? m_Handoff + 1 : 0, static_cast<std::size_t>(-1),
			m_Leaving == 0 };
		static const TextComposition none{};
		const auto& composition = span.Composition ? input.Composition : none;
		// The pointer: a press places the caret (Shift extends), a drag extends, by last frame's text position.
		const auto entry = m_Cache.find(key);
		const auto left = input.GetMouseButtonState(MouseButton::Left);
		if (entry != m_Cache.end() && input.HasCursorPosition && !composition.IsActive() &&
			((left.Pressed && m_Hovered == key) || (left.Down && !left.Pressed && m_Active == key)))
		{
			const auto offset = Text::OffsetAt(layout(edit.GetValue()), (m_CursorX - entry->second.TextX) * m_Scale,
				(m_CursorY - entry->second.TextY) * m_Scale);
			edit.Place(offset, !left.Pressed || (input.GetModifiers() & Modifier::Shift) != Modifier::None);
		}
		const auto end = edit.Apply(input, layout, m_RightToLeft, span);
		value = edit.GetValue();
		if (end != TextEditEnd::None)
		{
			result.Clicked = end == TextEditEnd::Keep;
			result.Focused = false;
			m_Focused = 0;
			m_Edit.reset();
			m_EditId = 0;
			m_Elements[index].Content = value;
			m_Elements[index].State = result;
			return result;
		}
		if (edit.GetCaret() != caret || edit.GetAnchor() != anchor || edit.GetValue() != before || !input.Typed.empty())
			m_BlinkStart = now;
		auto& element = m_Elements[index];
		std::uint32_t compositionStart = 0;
		std::uint32_t displayCaret = 0;
		element.Content = edit.Display(composition, compositionStart, displayCaret);
		element.Editing = true;
		element.Caret = displayCaret;
		element.Anchor = composition.IsActive() ? displayCaret : edit.GetAnchor();
		element.CompositionStart = compositionStart;
		element.CompositionEnd = compositionStart + static_cast<std::uint32_t>(composition.Text.size());
		element.TargetStart = compositionStart + composition.TargetStart;
		element.TargetEnd = compositionStart + composition.TargetEnd;
		element.State = result;
		return result;
	}

	CursorShape UiContext::GetCursorShape() const noexcept
	{
		return m_Hovered != 0 && m_TextFields.contains(m_Hovered) ? CursorShape::Text : CursorShape::Arrow;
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

	void UiContext::Focus(std::string_view id)
	{
		m_FocusRequest = MakeId(id);
	}

	bool UiContext::IsCapturingInput() const noexcept
	{
		return m_Focused != 0 || m_Hovered != 0 || m_Active != 0;
	}

	void UiContext::Layout()
	{
		if (m_Elements.empty())
			return;
		// One Yoga tree per frame from the element list (UIDesign.md section 3). A HUD or menu has tens
		// of elements; per-ID retained nodes with dirty flags arrive with editor-sized trees.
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
			if (element.Kind == ElementKind::TextField)
			{
				auto& measure = measures[index];
				measure.Text = &m_Text;
				measure.Style = FieldStyleOf(element.Look);
				measure.Scale = m_Scale;
				measure.Field = true;
				YGNodeSetContext(node, &measure);
				YGNodeSetMeasureFunc(node, &MeasureText);
			}
			else if (element.Kind == ElementKind::Text || element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle)
			{
				auto& measure = measures[index];
				measure.Text = &m_Text;
				measure.Content = &element.Content;
				measure.Style = TextStyleOf(element, element.Look.Wrap ? 1.0f : 0.0f);
				measure.Scale = m_Scale;
				measure.Extra = element.Kind == ElementKind::Toggle ? element.Look.FontSize * (ToggleBox + ToggleGap) : 0.0f;
				YGNodeSetContext(node, &measure);
				YGNodeSetMeasureFunc(node, &MeasureText);
			}
			YGNodeRef parent = element.Parent == NoParent ? root : nodes[element.Parent];
			YGNodeInsertChild(parent, node, YGNodeGetChildCount(parent));
		}
		YGNodeCalculateLayout(root, m_Width, m_Height, m_RightToLeft ? YGDirectionRTL : YGDirectionLTR);
		for (std::size_t index = 0; index < m_Elements.size(); ++index)
		{
			auto& element = m_Elements[index];
			const float parentX = element.Parent == NoParent ? 0.0f : m_Elements[element.Parent].X;
			const float parentY = element.Parent == NoParent ? 0.0f : m_Elements[element.Parent].Y;
			element.X = parentX + YGNodeLayoutGetLeft(nodes[index]);
			element.Y = parentY + YGNodeLayoutGetTop(nodes[index]);
			element.Width = YGNodeLayoutGetWidth(nodes[index]);
			element.Height = YGNodeLayoutGetHeight(nodes[index]);
		}
		YGNodeFreeRecursive(root);
		YGConfigFree(config);
	}

	void UiContext::Draw(std::vector<OverlayQuad>& out)
	{
		const std::array<float, 4> clip{ -1.0e9f, -1.0e9f, 1.0e9f, 1.0e9f };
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
			out.push_back(quad);
		};
		for (const auto& element : m_Elements)
		{
			const auto& look = element.Look;
			Color fill = look.Background;
			Color border = look.BorderColor;
			float borderWidth = look.BorderWidth;
			if (element.Kind == ElementKind::TextField && element.State.Focused)
			{
				border = border.A > 0.0f ? border : Color{ 1.0f, 1.0f, 1.0f, 0.9f };
				borderWidth = std::max(borderWidth, 2.0f);
			}
			if (element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle)
			{
				if (element.State.Pressed)
					fill = Shade(fill, -0.15f);
				else if (element.State.Hovered)
					fill = Shade(fill, 0.12f);
				if (element.State.Focused)
				{
					// The focus ring: the border color, or a light outline when the style has none.
					border = border.A > 0.0f ? border : Color{ 1.0f, 1.0f, 1.0f, 0.9f };
					borderWidth = std::max(borderWidth, 2.0f);
				}
			}
			box(element.X, element.Y, element.Width, element.Height, fill, border, borderWidth, look.CornerRadius);
			// The content box inside the border and padding, as Yoga laid it out: Padding.Left and
			// Right are the start and end edges, so they swap from right to left (CQ-MEDIA-01).
			const float inset = look.BorderWidth;
			const float contentX = element.X + inset + (m_RightToLeft ? look.Padding.Right : look.Padding.Left);
			const float contentY = element.Y + inset + look.Padding.Top;
			const float contentWidth = std::max(0.0f, element.Width - 2.0f * inset - look.Padding.Left - look.Padding.Right);
			const float contentHeight = std::max(0.0f, element.Height - 2.0f * inset - look.Padding.Top - look.Padding.Bottom);
			if (element.Kind == ElementKind::Image && element.HasTexture)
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
				out.push_back(quad);
			}
			if (element.Kind == ElementKind::TextField)
			{
				DrawField(element, contentX, contentY, contentWidth, contentHeight, out);
				continue;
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
		}
	}

	void UiContext::DrawField(const Element& element, float x, float y, float width, float height,
		std::vector<OverlayQuad>& out)
	{
		const auto& look = element.Look;
		const auto& block = m_Text.Layout(element.Content, FieldStyleOf(look));
		const float textWidth = block.Width / m_Scale;
		const auto place = Text::CaretAt(block, element.Caret);
		// Text that fits sits at the start edge; longer text scrolls so the caret stays inside.
		float textX = m_RightToLeft ? x + width - textWidth : x;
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
		const std::array<float, 4> clip{ std::floor(x * m_Scale), std::floor(y * m_Scale), std::ceil((x + width) * m_Scale),
			std::ceil((y + height) * m_Scale) };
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
			Color selection = look.TextColor;
			selection.A *= 0.35f;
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
		Layout();
		m_TextFields.clear();
		for (const auto& element : m_Elements)
		{
			auto& entry = m_Cache[element.Id];
			const float textX = entry.TextX;
			const float textY = entry.TextY;
			entry = { element.X, element.Y, element.Width, element.Height, m_Frame,
				element.Kind == ElementKind::Button || element.Kind == ElementKind::Toggle ||
				element.Kind == ElementKind::TextField, textX, textY };
			if (element.Kind == ElementKind::TextField)
				m_TextFields.insert(element.Id);
		}
		// A focused field that was not declared this frame ends its edit.
		if (m_Edit && m_Focused != m_EditId)
		{
			m_Edit.reset();
			m_EditId = 0;
		}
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
