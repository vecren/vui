export module vui.examples.gallery:controls;
import :choices;
import :style;
import :glass;
import :parts;
import vui.compose;
import rstd;

namespace examples::gallery::detail {
namespace {
constexpr Scalar max_power = 100;
constexpr Scalar column_gap = 12;
constexpr Scalar field_inset = 10;
constexpr ref<str> qualities[]{"Performance"_str, "Balanced"_str, "Detail"_str};
constexpr ref<str> difficulties[]{"Easy"_str, "Normal"_str, "Hard"_str};

struct ControlSettings {
    Scalar power{60};
    unsigned quality{1}, difficulty{1};
    bool effects{true}, grid{true};

    friend auto operator==(ControlSettings, ControlSettings) -> bool = default;
};

struct MeterPaint {
    using Node = MeterPaint;
    Scalar fraction;

    auto eq(const MeterPaint &other) const noexcept -> bool { return fraction == other.fraction; }
    auto ne(const MeterPaint &other) const noexcept -> bool { return !eq(other); }

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }

    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.fraction = fraction;
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
        auto &paint = modifier.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        if (size.width <= 0 || size.height <= 0)
            return Ok(empty{});
        const auto height = rstd::min(size.height, Scalar(6));
        const auto y = (size.height - height) / 2;
        canvas.fill(Shape::capsule({0, y, size.width, height}), white(.11f));
        if (fraction > 0)
            canvas.fill(Shape::capsule({0, y, size.width * fraction, height}), white(.48f));
        return Ok(empty{});
    }
};

auto meter_track(Scalar fraction) -> cx::Element {
    return cx::native(LayoutKind::Leaf)
        .hit_test_visible(false)
        .modifier(cx::Modifier {}.width(cx::Fill).height(12))
        .behavior(MeterPaint { fraction });
}

auto value_heading(ref<str> name, Scalar value) -> cx::Element {
    auto number = rstd::format("{}%", unsigned(value));
    return cx::stack(
        { .modifier = cx::Modifier {}.width(cx::Fill).height(22), .align = { .y = cx::Align::Center }, .hit_self = false },
        {
            label(name, 14, foreground, true),
            cx::stack_item({ .align = { .x = cx::Align::End } }, cx::text(number.as_str()).format(text_format(14, false, true)).color(muted).style(label_style().build())),
        });
}

auto power_input(Scalar value, cx::State<ControlSettings> settings) -> cx::Element {
    auto thumb = cx::native(LayoutKind::Leaf)
                     .style(NodeStyleBuilder {}.radius(8).background(foreground).build())
                     .hit_test_visible(false)
                     .modifier(cx::Modifier {}.size(16, 16));
    auto slider =
        control_finish(cx::slider(
                           meter_track(value / max_power),
                           rstd::move(thumb),
                           value,
                           [settings](Scalar next) {
                               return settings.update([next](ControlSettings current) {
                                   current.power = next;
                                   return current;
                               });
                           },
                           { .maximum = max_power, .step = 5 },
                           "Power"_str)
                           .style(NodeStyleBuilder {}.radius(6).build())
                           .modifier(cx::Modifier {}.width(cx::Fill).height(36)),
                       false);
    return cx::Column { value_heading("Power"_str, value), rstd::move(slider) }.hit_self(false).modifier(cx::Modifier {}.width(cx::Fill));
}

auto output_meter(Scalar value) -> cx::Element {
    auto body = cx::Column { value_heading("Output"_str, value), meter_track(value / max_power) }.hit_test_visible(false).modifier(cx::Modifier {}.width(cx::Fill));
    return cx::with_semantics(rstd::move(body), {.role = SemanticsRole::ProgressBar,
                                                 .label = String::make("Output"_str),
                                                 .merge_descendants = true,
                                                 .progress = Some(SemanticsProgress{0, max_power, Some(value)})});
}

struct PreviewPaint {
    using Node = PreviewPaint;
    static constexpr bool auto_invalidate = false;
    ControlSettings settings;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }

    auto update(Node &node, cx::BehaviorContext &context) const -> cx::ComposeResult<empty> {
        if (node.settings == settings)
            return Ok(empty {});
        node.settings = settings;
        context.invalidate_draw();
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
        auto &paint = modifier.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        if (size.width <= 0 || size.height <= 0)
            return Ok(empty{});
        const auto bounds = Shape::rounded_rect({0, 0, size.width, size.height}, 8);
        canvas.fill(bounds, field_surface);
        canvas.save();
        canvas.clip(bounds);
        if (settings.grid) {
            constexpr Scalar spacing = 14;
            for (Scalar x = spacing; x < size.width; x += spacing)
                canvas.rect({x, 0, 1, size.height}, white(.045f));
            for (Scalar y = spacing; y < size.height; y += spacing)
                canvas.rect({0, y, size.width, 1}, white(.045f));
        }
        const Point center{size.width / 2, size.height / 2};
        const auto radius = rstd::min(size.width, size.height) * (.13 + .19 * settings.power / max_power);
        const auto ink = Color::from_srgba8(165, 179, 203).unwrap();
        if (settings.effects) {
            for (unsigned i{}; i <= settings.quality; ++i) {
                const auto spread = radius + 5 * (i + 1);
                canvas.fill(Shape::circle(center, spread), ink.modulate(white(.08f)));
            }
        }
        canvas.fill(Shape::circle(center, radius), ink.modulate(white(.40f)));
        canvas.border(Shape::circle(center, radius), 1, ink.modulate(white(.78f)));
        canvas.restore();
        canvas.border(bounds, 1, white(.025f));
        return Ok(empty{});
    }
};

struct FieldChrome {
    Scalar radius;
};

struct FieldChromeNode {
    Scalar radius;
    bool focused {};

    void handle(EventContext &context, const RoutedEvent &event) {
        if (event.current != event.target)
            return;
        if (event.input.type != EventType::FocusGained && event.input.type != EventType::FocusLost)
            return;
        focused = event.input.type == EventType::FocusGained;
        context.document().invalidate_paint(event.current).unwrap();
    }

    auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
        auto &paint = modifier.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        const auto outline = Shape::rounded_rect({0, 0, size.width, size.height}, radius);
        canvas.fill(outline, field_surface);
        auto drawn = modifier.draw_content();
        if (drawn.is_err())
            return drawn;
        canvas.border(outline, 1, focused ? white(.68f) : white(.045f));
        return Ok(empty{});
    }
};
} // namespace
} // namespace examples::gallery::detail

template <>
struct rstd::Impl<vui::compose::ModifierNodeElement, examples::gallery::detail::FieldChrome>
    : rstd::ImplBase<examples::gallery::detail::FieldChrome> {
    using Node = examples::gallery::detail::FieldChromeNode;

    auto create() const -> vui::compose::ComposeResult<Node> { return rstd::Ok(Node { .radius = self().radius }); }

    auto update(Node &node, vui::compose::BehaviorContext &) const -> vui::compose::ComposeResult<empty> {
        node.radius = self().radius;
        return rstd::Ok(empty {});
    }
};

template <>
struct rstd::Impl<rstd::cmp::PartialEq<examples::gallery::detail::FieldChrome>, examples::gallery::detail::FieldChrome>
    : rstd::DefaultInImpl<rstd::cmp::PartialEq<examples::gallery::detail::FieldChrome>, examples::gallery::detail::FieldChrome> {
    auto eq(const examples::gallery::detail::FieldChrome &other) const noexcept -> bool { return self().radius == other.radius; }
};

namespace examples::gallery::detail {
namespace {

auto text_input(const TextEdit &edit) -> cx::Element {
    TextFieldStyle appearance;
    appearance.format = text_format(16);
    appearance.text = foreground;
    appearance.placeholder = muted;
    appearance.caret = foreground;
    appearance.composition = muted;
    appearance.selection = white(.22f);
    return cx::basic_text_field(edit, { .appearance = appearance, .placeholder = String::make("Enter a name"_str), .semantic_label = String::make("Text input"_str) })
        .modifier(cx::Modifier {}.width(cx::Fill).height(44).then(cx::Modifier {}.then(FieldChrome { 7 }).padding(field_inset)));
}

struct CaptureDemoState {
    Scalar position { .25 };
    unsigned observer_cancels {}, drag_cancels {};
    bool observe { true }, capture { true }, dragging {};

    auto operator==(const CaptureDemoState &) const -> bool = default;
};

struct PointerObserver {
    using Node = PointerObserver;
    cx::State<CaptureDemoState> state;
    Option<PointerKey> pointer;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { state }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.state = state;
        return Ok(empty {});
    }

    void handle(EventContext &, const RoutedEvent &event) {
        const auto &input = event.input;
        const PointerKey key { input.device, input.pointer };
        const bool primary = input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary;
        if (input.type == EventType::PointerDown && primary && !pointer) {
            pointer = Some(PointerKey(key));
        } else if (pointer == Some(PointerKey(key))) {
            if (input.type == EventType::PointerCancel) {
                pointer = None();
                state.update([](CaptureDemoState value) {
                         ++value.observer_cancels;
                         return value;
                     })
                    .unwrap();
            } else if (input.type == EventType::PointerUp && primary) {
                pointer = None();
            }
        }
    }
};

struct DragCapture {
    using Node = DragCapture;
    cx::State<CaptureDemoState> state;
    Option<PointerKey> pointer;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { state }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.state = state;
        return Ok(empty {});
    }

    void move(EventContext &context, const RoutedEvent &event, bool dragging) {
        const auto *visual = context.visual(event.current);
        if (!visual || visual->layout_bounds.width <= 0)
            return;
        const auto position = rstd::min(Scalar(1), rstd::cmp::max(Scalar(0), event.local.x / visual->layout_bounds.width));
        state.update([position, dragging](CaptureDemoState value) {
                 value.position = position;
                 value.dragging = dragging;
                 return value;
             })
            .unwrap();
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        const auto &input = event.input;
        const PointerKey key { input.device, input.pointer };
        const bool primary = input.pointer_kind == PointerKind::Touch || input.button == PointerButton::Primary;
        if (input.type == EventType::PointerDown && primary && !pointer && event.current == event.target) {
            context.retain_focus_on_pointer_press();
            if (context.capture_pointer(PointerCaptureMode::Exclusive).is_ok()) {
                pointer = Some(PointerKey(key));
                move(context, event, true);
            }
            return;
        }
        if (pointer != Some(PointerKey(key)))
            return;
        if (input.type == EventType::PointerMove) {
            move(context, event, true);
        } else if (input.type == EventType::PointerUp && primary) {
            pointer = None();
            move(context, event, false);
            (void)context.release_pointer();
        } else if (input.type == EventType::PointerCancel || input.type == EventType::CaptureLost) {
            pointer = None();
            state.update([cancelled = input.type == EventType::PointerCancel](CaptureDemoState value) {
                     value.dragging = false;
                     value.drag_cancels += cancelled;
                     return value;
                 })
                .unwrap();
        }
    }
};

struct CaptureShortcuts {
    using Node = CaptureShortcuts;
    cx::State<CaptureDemoState> state;
    bool observe;

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.state = state;
        return Ok(empty {});
    }
    auto delegates(const Node &, cx::ModifierDelegates &children) const -> cx::ComposeResult<empty> {
        if (observe)
            children.add(PointerObserver { state });
        return Ok(empty {});
    }

    void handle(EventContext &context, const RoutedEvent &event) {
        const auto &input = event.input;
        if (input.type != EventType::KeyDown || input.repeat || !input.modifiers.control)
            return;
        if (input.key != Key::O && input.key != Key::D)
            return;
        state.update([key = input.key](CaptureDemoState value) {
                 if (key == Key::O)
                     value.observe = !value.observe;
                 else
                     value.capture = !value.capture;
                 return value;
             })
            .unwrap();
        context.prevent_default();
        context.stop_propagation();
    }
};

auto action_button(ref<str> name, bool primary, auto action, bool enabled = true,
                   ButtonOptions options = {.focus_on_press = false}) -> cx::Element {
    return finished_button(button_label(name, enabled ? foreground : muted), rstd::move(action), button_style(primary), primary && enabled, options)
        .style(NodeStyleBuilder {}.enabled(enabled).build())
        .modifier(cx::Modifier {}.height(44).then(cx::Modifier {}.then(cx::semantics({ .label = Some(String::make(name)) }))));
}

auto settings_panel(ref<str> name, Vec<cx::Element> items, Scalar width) -> cx::Element {
    items.insert(usize(), label(name, 18, foreground, true));
    return glass(LayoutKind::Column, rstd::move(items), {}, { .gap = 10 }).style(NodeStyleBuilder {}.radius(panel_radius).build()).modifier(cx::Modifier {}.width(width).padding(panel_padding));
}

struct OrderLayoutProbe {
    struct Node {
        static constexpr bool observes_layout = true;
        cx::State<Scalar> height;

        auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node>) -> cx::ComposeResult<cx::EffectLease> {
            auto binding = context.on_layout_changed([height = height](const Option<ModifierCoordinates> &layout) {
                (void)height.set(layout ? layout->size.height : 0);
            });
            if (binding.is_err())
                return Err(cx::ComposeError(cx::ComposeStage::Effect, Some(binding.unwrap_err())));
            return Ok(cx::EffectLease([binding = binding.unwrap()]() mutable { binding.disconnect(); }));
        }
    };

    cx::State<Scalar> height;
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { height }); }
    auto update(Node &, cx::BehaviorContext &) const -> cx::ComposeResult<empty> { return Ok(empty {}); }
};

[[vui::compose]]
auto order_preview(ref<str> name, const cx::Modifier &frame, bool padding_first) -> cx::Element {
    const auto clicks = cx::state(0u);
    const auto height = cx::state(Scalar(0));
    const auto count = clicks.get();
    const auto caption = rstd::format("{} {} · {} px", count, count == 1 ? "click"_str : "clicks"_str, Index(height.get()));
    const auto fill_and_click = cx::Modifier {}
        .background(white(.16f))
        .then(OrderLayoutProbe { height })
        .then(cx::semantics({ .role = Some(SemanticsRole::Button), .label = Some(String::make(name)) }))
        .then(cx::clickable([clicks] {
            clicks.update([](unsigned count) { return count + 1; }).unwrap();
        }));
    const auto padding = cx::Modifier {}.padding(Insets { 16, 12, 16, 12 });
    const auto chain = frame.then(padding_first ? padding.then(fill_and_click) : fill_and_click.then(padding));
    auto target = cx::stack({ .align = { .x = cx::Align::Center, .y = cx::Align::Center } }, { button_label(caption.as_str()) })
                      .hit_self(false)
                      .modifier(cx::Modifier {}.width(cx::Fill).height(64).then(chain));
    return cx::column(
               { .gap = 5 },
               {
                   label(name, 12, muted),
                   rstd::move(target),
               })
        .hit_self(false);
}

[[vui::compose]]
auto modifier_order_panel(Scalar width) -> cx::Element {
    const auto frame = cx::Modifier {}.clip(10).background(field_surface);
    return settings_panel("Modifier order"_str,
                          cx::elements({ cx::row(
                                             { .gap = 10 },
                                             {
                                                 cx::row_item({ .weight = 1 }, order_preview("Fill + click first"_str, frame, false)),
                                                 cx::row_item({ .weight = 1 }, order_preview("Padding first"_str, frame, true)),
                                             })
                                             .hit_self(false) }),
                          width);
}

const cx::CompositionLocal<Color> local_chip_color { control_surface };
const ParentDataKey<bool> chip_at_end;
const ParentDataKey<Scalar> chip_inset;

struct MountedColor {
    struct Node {
        Option<cx::ModifierLocal<Color>> color;

        auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node>) -> cx::ComposeResult<cx::EffectLease> {
            auto local = context.local(local_chip_color);
            if (local.is_err())
                return Err(local.unwrap_err());
            color = Some(local.unwrap());
            return Ok(cx::EffectLease {});
        }

        auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
            if (color) {
                auto value = color->read();
                if (value.is_err())
                    return Err(UiError::Cancelled);
                auto &paint = context.paint();
                const auto size = paint.size();
                paint.canvas().rect({ 0, 0, size.width, size.height }, value->value(), 8);
            }
            return context.draw_content();
        }
    };

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node {}); }
    auto update(Node &, cx::BehaviorContext &) const -> cx::ComposeResult<empty> { return Ok(empty {}); }
};

struct ChipLayout {
    auto measure(LayoutMeasureContext &context, LayoutConstraints limits) -> Result<Size, UiError> {
        const auto width = limits.max_width.unwrap_or(rstd::cmp::max(limits.min_width, Scalar(224)));
        auto height = limits.min_height;
        for (usize i {}; i < context.child_count(); ++i) {
            const auto inset = context.child_parent_data(i, chip_inset);
            const auto available = rstd::cmp::max(Scalar(0), width / 2 - (inset ? *inset : 0));
            auto size = context.measure_child(i, { Some(Scalar(available)), limits.max_height });
            if (size.is_err())
                return Err(size.unwrap_err());
            height = rstd::cmp::max(height, size->height);
        }
        return Ok(Size { width, height });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        for (usize i {}; i < context.child_count(); ++i) {
            auto child = context.desired_child(i);
            if (child.is_err())
                return Err(child.unwrap_err());
            const auto inset = context.child_parent_data(i, chip_inset);
            const auto at_end = context.child_parent_data(i, chip_at_end);
            const auto offset = inset ? *inset : 0;
            const auto x = at_end && *at_end ? size.width - child->width - offset : offset;
            auto placed = context.arrange_child(i, { x, 0, child->width, child->height });
            if (placed.is_err())
                return placed;
        }
        return Ok(empty {});
    }
};

[[vui::compose]]
auto modifier_context_panel(Scalar width) -> cx::Element {
    const auto swapped = cx::state(false);
    const auto at_end = swapped.get();
    const auto shared = cx::Modifier {}.then(MountedColor {});
    auto chip = [&](ref<str> text, Color color, bool end, Scalar inset) {
        auto body = cx::stack({ .align = { .x = cx::Align::Center, .y = cx::Align::Center } }, { button_label(text) })
                        .hit_self(false)
                        .modifier(cx::Modifier {}.size(96, 34).then(shared.then(cx::parent_data(chip_at_end, end)).then(cx::parent_data(chip_inset, inset))));
        return cx::provide({ local_chip_color.provides(color) }, rstd::move(body));
    };
    auto pair = layout_part(ChipLayout {}, cx::elements({
                                               chip("Cool"_str, { .04, .20, .28, 1 }, at_end, 4),
                                               chip("Warm"_str, { .34, .12, .06, 1 }, !at_end, 8),
                                           }))
                    .hit_self(false)
                    .modifier(cx::Modifier {}.width(cx::Fill));
    auto swap = action_button("Swap positions"_str, false, [swapped, at_end] {
                    (void)swapped.set(!at_end);
                }).modifier(cx::Modifier {}.width(128));
    return settings_panel("Modifier context"_str, cx::elements({ rstd::move(pair), rstd::move(swap) }), width);
}

[[vui::compose]]
auto input_panel(const TextEdit &edit, Scalar width) -> cx::Element {
    auto state = cx::state(CaptureDemoState {});
    const auto view = state.get();
    auto meter = meter_track(view.position);
    auto drag = cx::stack({ .modifier = cx::Modifier {}.width(cx::Fill).height(38).background(view.dragging ? pressed_surface : control_surface, 6).padding(8), .align = { .y = cx::Align::Center } }, { rstd::move(meter) });
    if (view.capture)
        drag = rstd::move(drag).behavior(DragCapture { state });
    const auto status = rstd::format("Observer {} ({})  ·  Drag {} ({})",
                                     view.observe ? "on"_str : "off"_str,
                                     view.observer_cancels,
                                     view.capture ? "on"_str : "off"_str,
                                     view.drag_cancels);
    auto fields = cx::column(
                      { .gap = 10 },
                      {
                          text_input(edit),
                          label("Ctrl+O Observer · Ctrl+D Drag"_str, 11, muted),
                          label(status.as_str(), 12, muted),
                          rstd::move(drag),
                      })
                      .hit_self(false)
                      .modifier(cx::Modifier {}.width(cx::Fill))
                      .behavior(CaptureShortcuts { state, view.observe });
    return settings_panel("Text input"_str, cx::elements({ rstd::move(fields) }), width);
}
} // namespace

[[vui::compose]]
auto controls(cx::Borrowed<state::Cell<bool>> dialog_open, const TextEdit &edit, Scalar width) -> cx::Element {
    const bool wide = width >= 540;
    const auto left_width = wide ? (width - column_gap) * .55 : width;
    const auto right_width = wide ? width - column_gap - left_width : width;
    auto settings = cx::state(ControlSettings{});
    const auto view = settings.get();

    Vec<ChoiceItem> quality_choices;
    for (unsigned i{}; i < 3; ++i) {
        quality_choices.push({qualities[i], [settings, i] {
                                  settings
                                      .update([i](ControlSettings current) {
                                          current.quality = i;
                                          return current;
                                      })
                                      .unwrap();
                              },
                              true, view.quality == i});
    }
    auto adjustments =
        settings_panel("Adjustments"_str,
                       cx::elements({divider(), power_input(view.power, settings), output_meter(view.power),
                                     select_menu("Quality"_str, qualities[view.quality], rstd::move(quality_choices))}),
                       left_width);
    auto input = input_panel(edit, left_width);

    auto effects = toggle_control("Effects"_str, view.effects, SemanticsRole::Switch, [settings] {
                                      settings
                                          .update([](ControlSettings current) {
                                              current.effects = !current.effects;
                                              return current;
                                          })
                                          .unwrap();
                                  });
    auto grid = toggle_control("Show grid"_str, view.grid, SemanticsRole::Checkbox, [settings] {
                                   settings
                                       .update([](ControlSettings current) {
                                           current.grid = !current.grid;
                                           return current;
                                       })
                                       .unwrap();
                               });
    Vec<cx::Element> modes;
    for (unsigned i{}; i < 3; ++i) {
        modes.push(toggle_control(difficulties[i], view.difficulty == i, SemanticsRole::RadioButton,
                                  [settings, i] {
                                      settings
                                          .update([i](ControlSettings current) {
                                              current.difficulty = i;
                                              return current;
                                          })
                                          .unwrap();
                                  })
                       .key(cx::Key{i + 1}));
    }

    auto preview =
        cx::native(LayoutKind::Leaf)
            .hit_test_visible(false)
            .modifier(cx::Modifier {}.width(cx::Fill).height(64))
            .behavior(PreviewPaint { view });
    auto actions = cx::row(
                       { .gap = 8 },
                       {
                           cx::row_item({ .weight = 1.6 }, action_button("Open dialog"_str, true, [dialog_open] {
                                            dialog_open->set(true).unwrap();
                                        },
                                                                         true,
                                                                         { .focus_on_press = true })),
                           cx::row_item({ .weight = 1 }, action_button("Reset"_str, false, [settings, edit = edit.clone()]() mutable {
                                            settings.set(ControlSettings {}).unwrap();
                                            edit.set_text(""_str).unwrap();
                                        })),
                       })
                       .hit_self(false)
                       .modifier(cx::Modifier {}.width(cx::Fill));
    auto selection = settings_panel(
        "Selection"_str,
        cx::elements(
            { divider(), rstd::move(effects), rstd::move(grid), rstd::move(preview), label("Difficulty"_str, 14, muted, true), cx::column({ .gap = 2 }, rstd::move(modes)).modifier(cx::Modifier {}.width(cx::Fill)), divider(), rstd::move(actions) }),
        right_width);

    auto fields = cx::column({ .gap = column_gap }, { rstd::move(adjustments), modifier_order_panel(left_width), modifier_context_panel(left_width), rstd::move(input) });
    auto items = cx::elements({rstd::move(fields), rstd::move(selection)});
    auto columns = wide ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = column_gap, .hit_self = false }, rstd::move(items)) : cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = column_gap, .hit_self = false }, rstd::move(items));
    return cx::scroll_view(rstd::move(columns), touch_scroll()).modifier(fill_size());
}

[[vui::compose]]
auto controls_dialog(cx::Borrowed<state::Cell<bool>> shown, state::Value<Insets> insets, const TextEdit &edit)
    -> cx::Element {
    const auto open = cx::read(shown->value());
    if (!open)
        return cx::Stack{}.style(NodeStyleBuilder{}.hit_self(false).build());
    const auto area = cx::read(insets);
    const auto text = cx::snapshot(edit.value());
    const auto can_clear = !text.value().text.text()->is_empty();
    auto cancel_ref = cx::node();
    auto cancel = action_button("Cancel"_str, false, [shown] {
                      shown->set(false).unwrap();
                  }).modifier(cx::Modifier {}.width(88))
                      .reference(cancel_ref);
    auto clear = action_button(
                     "Clear"_str,
                     true,
                     [shown, edit = edit.clone()]() mutable {
                         edit.set_text(""_str).unwrap();
                         shown->set(false).unwrap();
                     },
                     can_clear)
                     .modifier(cx::Modifier {}.width(88));
    auto panel = cx::with_semantics(glass(LayoutKind::Column,
                                          cx::elements({ label("Clear text?"_str, 20, foreground, true),
                                                         cx::row({ .gap = 8 }, { rstd::move(cancel), rstd::move(clear) }) }),
                                          { .blur = 12, .tint = Color::from_srgba8(16, 16, 16, 168).unwrap() },
                                          { .gap = 14 })
                                        .style(NodeStyleBuilder {}.radius(panel_radius).build())
                                        .modifier(cx::Modifier {}.width(280).padding(18)),
                                    { .role = SemanticsRole::Dialog, .label = String::make("Clear text?"_str) });
    cx::PopupOptions options;
    options.initial_focus = Some(rstd::move(cancel_ref));
    options.backdrop = {0, 0, 0, .32f};
    options.content_insets = area;
    return cx::dialog(
        rstd::move(panel), [shown](PopupCloseReason) { shown->set(false).unwrap(); }, rstd::move(options));
}

} // namespace examples::gallery::detail
