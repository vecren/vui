export module vui.examples.gallery:choices;
import :style;
import :glass;
import vui.compose;
import rstd;

using rstd::rc::Rc;

namespace examples::gallery::detail {
using namespace rstd::literals;

struct ChoiceItem {
    ref<str> label;
    cx::Action<void()> action;
    bool enabled { true };
    bool selected {};
};

struct ChoiceRequest {
    cx::NodeRef anchor;
    Rc<Vec<ChoiceItem>> items;
};

struct ActiveChoice {
    Rc<ChoiceRequest> request;

    friend auto operator==(const ActiveChoice &a, const ActiveChoice &b) -> bool {
        return a.request.get() == b.request.get();
    }
};

using ChoiceState = state::Cell<ActiveChoice>;
inline const cx::CompositionLocal<Option<cx::Borrowed<ChoiceState>>> gallery_choice_state { None() };

namespace {
constexpr Scalar menu_row_height = 38;
constexpr Scalar menu_padding = 4;
constexpr Scalar menu_margin = 8;
constexpr Scalar menu_gap = 4;
constexpr Scalar select_height = 44;

enum class Mark { Chevron,
                  Check,
                  Dots,
                  Checkbox,
                  Radio,
                  Switch };

struct ChoiceMark {
    using Node = ChoiceMark;
    Mark kind;
    bool checked {};
    Color color;

    auto eq(const ChoiceMark &other) const noexcept -> bool {
        return kind == other.kind && checked == other.checked && color == other.color;
    }
    auto ne(const ChoiceMark &other) const noexcept -> bool { return !eq(other); }

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        auto &paint = context.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        const Point center { size.width / 2, size.height / 2 };
        const auto x = center.x, y = center.y;
        if (kind == Mark::Switch) {
            const auto track = Shape::rounded_rect({ x - 18, y - 10.5, 36, 21 }, 10.5);
            canvas.fill(track, checked ? accent : control_surface);
            canvas.fill(Shape::circle({ x + (checked ? 7.5 : -7.5), y }, 7.5), checked ? on_accent : muted);
        } else if (kind == Mark::Radio) {
            canvas.border(Shape::circle(center, 8), 1.5, color);
            if (checked)
                canvas.fill(Shape::circle(center, 4.5), color);
        } else if (kind == Mark::Dots) {
            for (Scalar dx : { -5.0, 0.0, 5.0 })
                canvas.fill(Shape::circle({ x + dx, y }, 1.4), color);
        } else {
            if (kind == Mark::Checkbox) {
                const auto box = Shape::rounded_rect({ x - 9, y - 9, 18, 18 }, 5);
                if (checked)
                    canvas.fill(box, color);
                else
                    canvas.border(box, 1.25, color);
            }
            if (kind == Mark::Chevron || kind == Mark::Check || checked) {
                const bool chevron = kind == Mark::Chevron;
                PathCommand stroke[] {
                    { PathVerb::Move, chevron ? Point { x - 4, y - 2 } : Point { x - 3.5, y } },
                    { PathVerb::Line, chevron ? Point { x, y + 2 } : Point { x - 1, y + 2.5 } },
                    { PathVerb::Line, { x + 4, y - (chevron ? 2 : 3) } },
                };
                canvas.stroke_path(Path::create(slice<PathCommand>::from_raw_parts(stroke, usize(3))).unwrap(),
                                   kind == Mark::Checkbox ? on_accent : color,
                                   { .width = 1.5, .cap = StrokeCap::Round, .join = StrokeJoin::Round });
            }
        }
        return context.draw_content();
    }
};

auto mark(Mark kind, bool checked = false, Color color = foreground) -> cx::Element {
    return cx::native(LayoutKind::Leaf)
        .hit_test_visible(false)
        .modifier(cx::Modifier {}.width(kind == Mark::Switch ? 36 : 18).height(22))
        .behavior(ChoiceMark { kind, checked, color });
}

auto close_choice(cx::Borrowed<ChoiceState> state, const Rc<ChoiceRequest> &request) -> void {
    auto open = state::read(state->value()).unwrap();
    if (open.value().request.get() == request.get())
        state->set(ActiveChoice {}).unwrap();
}

struct ChoiceKeys {
    using Node = ChoiceKeys;
    Rc<Vec<cx::FocusRequester>> targets;
    Rc<ChoiceRequest> request;
    usize index;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.current != event.target || event.input.type != EventType::KeyDown)
            return;
        const auto count = targets->len();
        auto cursor = index;
        bool backwards = false;
        switch (event.input.key) {
        case Key::Home:
            cursor = count - usize(1);
            break;
        case Key::End:
            cursor = usize();
            backwards = true;
            break;
        case Key::Up:
            backwards = true;
            break;
        case Key::Down:
            break;
        default:
            return;
        }
        for (usize i; i < count; ++i) {
            cursor = backwards ? (cursor + count - usize(1)) % count : (cursor + usize(1)) % count;
            if ((*request->items)[cursor].enabled && (*targets)[cursor].request_focus().is_ok())
                break;
        }
        context.prevent_default();
        context.stop_propagation();
    }
};

struct ChoiceTrigger {};

auto choice_trigger(cx::Key key, ref<str> name, Option<ref<str>> value, Vec<ChoiceItem> items, bool compact = false) -> cx::Element {
    auto choices = rstd::rc::make_rc<Vec<ChoiceItem>>(rstd::move(items));
    return cx::component<ChoiceTrigger>(rstd::move(key), [name, value, choices, compact](cx::CompositionContext &context) {
        auto anchor = context.node(cx::Key { 1 }).unwrap();
        auto local = cx::read(gallery_choice_state);
        const bool enabled = local && !choices->is_empty();
        auto content =
            value ? cx::Element { cx::row({ .gap = 8, .align = cx::Align::Center }, {
                                                                                        cx::row_item({ .weight = 1 }, compact ? label(*value, 13) : cx::column({ .gap = 1 }, { label(name, 11, muted), label(*value, 14, foreground, true) })),
                                                                                        mark(Mark::Chevron, false, muted),
                                                                                    })
                                      .hit_test_visible(false)
                                      .modifier(cx::Modifier {}.width(cx::Fill).padding(Insets { 12, 4, 10, 4 })) }
                  : mark(Mark::Dots, false, muted);
        auto click = [local, anchor, choices] {
            if (local) {
                auto request = rstd::rc::make_rc<ChoiceRequest>(ChoiceRequest { anchor, choices });
                (*local)->set(ActiveChoice { rstd::move(request) }).unwrap();
            }
        };
        auto properties = Button::default_semantics();
        properties.label = String::make(name);
        if (value)
            properties.value = String::make(*value);
        auto appearance = value ? ButtonStyleBuilder {}.normal(field_surface).focused(field_surface).pressed(pressed_surface).radius(8).build()
                                : ButtonStyleBuilder {}
                                      .normal(white(0))
                                      .pressed(pressed_surface)
                                      .focused(control_surface)
                                      .radius(6)
                                      .build();
        return cx::with_semantics(
            finished_button(rstd::move(content), rstd::move(click), appearance, bool(value), { .focus_on_press = true })
                .style(NodeStyleBuilder {}.enabled(enabled).build())
                .modifier(cx::Modifier {}.width(value ? (compact ? 160 : 146) : 36).height(value && !compact ? select_height : 36))
                .reference(anchor),
            rstd::move(properties));
    });
}
} // namespace

auto select_menu(ref<str> name, ref<str> value, Vec<ChoiceItem> items, bool compact = false) -> cx::Element {
    return choice_trigger(cx::Key { name }, name, Some(value), rstd::move(items), compact);
}

auto action_menu(cx::Key key, ref<str> name, Vec<ChoiceItem> items) -> cx::Element {
    return choice_trigger(rstd::move(key), name, None(), rstd::move(items));
}

auto toggle_control(ref<str> title, bool checked, SemanticsRole role, cx::Action<void()> change) -> cx::Element {
    const auto kind = role == SemanticsRole::RadioButton ? Mark::Radio
                      : role == SemanticsRole::Switch    ? Mark::Switch
                                                         : Mark::Checkbox;
    auto content = cx::row({ .gap = 7, .align = cx::Align::Center }, { mark(kind, checked, checked ? accent : muted), label(title, 13, !checked && kind == Mark::Radio ? muted : foreground) })
                       .hit_test_visible(false)
                       .modifier(cx::Modifier {}.padding(1));
    auto properties = Button::default_semantics();
    properties.role = role;
    properties.label = String::make(title);
    properties.checked = Some(bool(checked));
    auto appearance =
        ButtonStyleBuilder {}.normal(white(0)).pressed(pressed_surface).focused(control_surface).radius(6).build();
    return cx::with_semantics(
        finished_button(rstd::move(content), rstd::move(change), appearance, false)
            .modifier(cx::Modifier {}.height(36)),
        rstd::move(properties));
}

[[vui::compose]]
auto choice_overlay(cx::Borrowed<ChoiceState> state, state::Value<Scalar> height) -> cx::Element {
    auto open = cx::read(state->value());
    if (!open.request)
        return cx::Stack {}.style(NodeStyleBuilder {}.hit_self(false).build());

    auto request = rstd::move(open.request);
    const auto available = cx::read(height);
    const auto limit =
        rstd::min(Scalar(224), rstd::cmp::max(menu_row_height + 2 * menu_padding, (available - select_height - 2 * (menu_margin + menu_gap)) / 2));
    const auto count = request->items->len();
    const auto extent = rstd::min(limit, Scalar(count.to_primitive()) * menu_row_height + 2 * menu_padding);
    auto targets = rstd::rc::make_rc<Vec<cx::FocusRequester>>();
    for (usize i; i < count; ++i)
        targets.get()->push(cx::FocusRequester {});
    Vec<cx::Element> rows;
    Option<cx::NodeRef> initial;
    for (usize i; i < count; ++i) {
        const auto &item = (*request->items)[i];
        cx::NodeRef node;
        if (item.enabled && (!initial || item.selected))
            initial = Some(cx::NodeRef(node));
        auto title = label(item.label, 14, item.enabled ? foreground : muted);
        auto check = mark(Mark::Check, false, item.selected ? accent : white(0));
        auto content = cx::row({ .gap = 8, .align = cx::Align::Center }, { cx::row_item({ .weight = 1 }, rstd::move(title)), rstd::move(check) }).hit_test_visible(false).modifier(cx::Modifier {}.width(cx::Fill).padding(8));
        auto button = finished_button(
                          rstd::move(content),
                          [state, request, action = item.action] {
                              close_choice(state, request);
                              action();
                          },
                          button_style(item.selected),
                          false)
                          .style(NodeStyleBuilder {}.enabled(item.enabled).build())
                          .modifier(cx::Modifier {}.width(cx::Fill).height(menu_row_height))
                          .reference(node)
                          .behavior(ChoiceKeys { targets, request, i });
        auto properties = Button::default_semantics();
        properties.label = String::make(item.label);
        properties.selected = item.selected ? Some(true) : None<bool>();
        rows.push(cx::focus_requester(cx::with_semantics(rstd::move(button), rstd::move(properties)), (*targets)[i]));
    }
    auto items = cx::Column { rstd::move(rows) }.modifier(cx::Modifier {}.width(cx::Fill).padding(menu_padding));
    auto scroll = cx::scroll_view(rstd::move(items), touch_scroll()).modifier(fill_size());
    auto panel = glass(cx::elements({ rstd::move(scroll) }), GlassSurface::Floating, 9)
                     .modifier(cx::Modifier {}.size(174, extent));
    cx::PopupOptions options;
    options.backdrop = white(0);
    options.content_insets = { menu_margin, menu_margin, menu_margin, menu_margin };
    options.initial_focus = rstd::move(initial);
    options.placement = Some(cx::PopupPlacement {
        request->anchor,
        [](Rect anchor, Rect area, Size size) {
            const auto below = anchor.y + anchor.height + menu_gap;
            const auto room_below = area.y + area.height - below;
            const auto room_above = anchor.y - menu_gap - area.y;
            const auto y =
                size.height <= room_below || room_below >= room_above ? below : anchor.y - menu_gap - size.height;
            return Point { anchor.x, y };
        } });
    return cx::popup(
        rstd::move(panel),
        [state, request](PopupCloseReason) {
            close_choice(state, request);
        },
        rstd::move(options));
}
} // namespace examples::gallery::detail
