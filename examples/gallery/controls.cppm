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

constexpr Scalar field_inset = 10;
constexpr ref<str> qualities[] { "Performance"_str, "Balanced"_str, "Detail"_str };
constexpr ref<str> difficulties[] { "Easy"_str, "Normal"_str, "Hard"_str };

} // namespace
struct ControlSettings {
    Scalar power { 60 };
    unsigned quality { 1 }, difficulty { 1 };
    bool effects { true }, grid { true };

    friend auto operator==(ControlSettings, ControlSettings) -> bool = default;
};

namespace {
struct MeterPaint {
    using Node = MeterPaint;
    Scalar fraction;
    bool output {};

    auto eq(const MeterPaint &other) const noexcept -> bool { return fraction == other.fraction && output == other.output; }
    auto ne(const MeterPaint &other) const noexcept -> bool { return !eq(other); }

    auto create() const -> cx::ComposeResult<Node> { return Ok(Node(*this)); }

    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node = *this;
        return Ok(empty {});
    }

    auto draw(ModifierDrawContext &modifier) -> Result<empty, UiError> {
        auto &paint = modifier.paint();
        auto &canvas = paint.canvas();
        const auto size = paint.size();
        if (size.width <= 0 || size.height <= 0)
            return Ok(empty {});
        if (output) {
            const auto step = size.width / 50;
            for (unsigned i = 0; i < 50; ++i)
                canvas.fill(Shape::rounded_rect({ i * step, 0, step * .72, size.height }, 1), i < fraction * 50 ? accent : track_surface);
        } else {
            const auto y = size.height / 2;
            canvas.fill(Shape::capsule({ 0, y - 2, size.width, 4 }), track_surface);
            if (fraction > 0)
                canvas.fill(Shape::capsule({ 0, y - 2, size.width * fraction, 4 }), accent);
            if (size.height >= 16)
                canvas.fill(Shape::circle({ 8 + (size.width - 16) * fraction, y }, 8), accent);
        }
        return Ok(empty {});
    }
};

auto meter_track(Scalar fraction, bool output = false, Scalar height = 12) -> cx::Element {
    return cx::native(LayoutKind::Leaf)
        .hit_test_visible(false)
        .modifier(cx::Modifier {}.width(cx::Fill).height(height))
        .behavior(MeterPaint { fraction, output });
}

auto value_heading(ref<str> name, Scalar value) -> cx::Element {
    auto number = name == "Power"_str ? rstd::format("{} %", unsigned(value)) : rstd::format("{} / 100", unsigned(value));
    return cx::stack(
        { .modifier = cx::Modifier {}.width(cx::Fill).height(22), .align = { .y = cx::Align::Center }, .hit_self = false },
        {
            label(name),
            cx::stack_item({ .align = { .x = cx::Align::End } }, cx::text(number.as_str()).format(text_format(14, false, true)).color(name == "Power"_str ? accent : muted).style(label_style().build())),
        });
}

auto power_input(Scalar value, cx::State<ControlSettings> settings) -> cx::Element {
    auto thumb = cx::native(LayoutKind::Leaf)
                     .style(NodeStyleBuilder {}.radius(8).background(accent).build())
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
    auto body = cx::column({ .gap = 8 }, { value_heading("Output"_str, value), meter_track(value / max_power, true, 17) }).hit_test_visible(false).modifier(cx::Modifier {}.width(cx::Fill));
    return cx::with_semantics(rstd::move(body), { .role = SemanticsRole::ProgressBar, .label = String::make("Output"_str), .merge_descendants = true, .progress = Some(SemanticsProgress { 0, max_power, Some(value) }) });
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
            return Ok(empty {});
        const auto bounds = Shape::rounded_rect({ 0, 0, size.width, size.height }, 8);
        canvas.fill(bounds, field_surface);
        canvas.save();
        canvas.clip(bounds);
        if (settings.grid) {
            constexpr Scalar spacing = 20;
            for (Scalar x = spacing; x < size.width; x += spacing)
                canvas.rect({ x, 0, 1, size.height }, white(.012f));
            for (Scalar y = spacing; y < size.height; y += spacing)
                canvas.rect({ 0, y, size.width, 1 }, white(.012f));
        }
        const Point center { size.width / 2, size.height / 2 };
        const auto radius = rstd::min(size.width, size.height) * (.13 + .19 * settings.power / max_power);
        if (settings.effects) {
            for (unsigned i {}; i <= settings.quality; ++i) {
                const auto spread = radius + 7 * (i + 1);
                canvas.fill(Shape::circle(center, spread), accent.modulate(white(.08f)));
            }
        }
        canvas.fill(Shape::circle(center, radius), accent.modulate(white(.68f)));
        canvas.border(Shape::circle(center, radius), 1, accent.modulate(white(.78f)));
        canvas.restore();
        canvas.border(bounds, 1, white(.025f));
        return Ok(empty {});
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
        const auto outline = Shape::rounded_rect({ 0, 0, size.width, size.height }, radius);
        canvas.fill(outline, field_surface);
        auto drawn = modifier.draw_content();
        if (drawn.is_err())
            return drawn;
        canvas.border(outline, 1, focused ? accent : edge);
        return Ok(empty {});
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
    appearance.format = text_format(14);
    appearance.text = foreground;
    appearance.placeholder = muted;
    appearance.caret = accent;
    appearance.composition = muted;
    appearance.selection = white(.22f);
    return cx::basic_text_field(edit, { .appearance = appearance, .placeholder = String::make("Enter a name"_str), .semantic_label = String::make("Text input"_str) })
        .modifier(cx::Modifier {}.width(cx::Fill).height(40).then(cx::Modifier {}.then(FieldChrome { 8 }).padding(field_inset)));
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
                   ButtonOptions options = { .focus_on_press = false }) -> cx::Element {
    return finished_button(button_label(name, enabled ? (primary ? on_accent : foreground) : muted), rstd::move(action), primary && enabled ? primary_style() : button_style(), primary && enabled, options)
        .style(NodeStyleBuilder {}.enabled(enabled).build())
        .modifier(cx::Modifier {}.height(36).then(cx::Modifier {}.then(cx::semantics({ .label = Some(String::make(name)) }))));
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
            return Ok(cx::EffectLease([binding = binding.unwrap()]() mutable {
                binding.disconnect();
            }));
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
                                    .background(control_surface, 6)
                                    .then(OrderLayoutProbe { height })
                                    .then(cx::semantics({ .role = Some(SemanticsRole::Button), .label = Some(String::make(name)) }))
                                    .then(cx::clickable([clicks] {
                                        clicks.update([](unsigned count) {
                                                  return count + 1;
                                              })
                                            .unwrap();
                                    }));
    const auto padding = cx::Modifier {}.padding(Insets { 16, 12, 16, 12 });
    const auto chain = frame.then(padding_first ? padding.then(fill_and_click) : fill_and_click.then(padding));
    auto target = cx::stack({ .align = { .x = cx::Align::Center, .y = cx::Align::Center } }, { label(caption.as_str(), 12, foreground, true) })
                      .hit_self(false)
                      .modifier(cx::Modifier {}.width(cx::Fill).height(64).then(chain));
    return cx::column(
               { .gap = 5, .align = cx::Align::Center },
               {
                   rstd::move(target),
                   label(name, 12, muted),
               })
        .hit_self(false);
}

[[vui::compose]]
auto modifier_order_panel(Scalar width) -> cx::Element {
    const auto frame = cx::Modifier {}.clip(10).background(field_surface);
    auto items = cx::elements({ order_preview("Fill + click first"_str, frame, false), order_preview("Padding first"_str, frame, true) });
    auto pair = width >= 300 ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = panel_gap },
                                       { cx::row_item({ .weight = 1 }, items[usize(0)]), cx::row_item({ .weight = 1 }, items[usize(1)]) })
                             : cx::column({ .gap = 12 }, rstd::move(items));
    return panel_column(cx::elements({ cx::row({ .modifier = cx::Modifier {}.height(36), .align = cx::Align::Center }, { label("Modifier order"_str, 17, foreground, true) }), rstd::move(pair) }), 16, 180);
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
        Scalar height {};
        for (usize i {}; i < context.child_count(); ++i) {
            const auto inset = context.child_parent_data(i, chip_inset);
            const auto available = rstd::cmp::max(Scalar(0), width / 2 - (inset ? *inset : 0));
            auto size = context.measure_child(i, { Some(Scalar(available)), limits.max_height });
            if (size.is_err())
                return Err(size.unwrap_err());
            height += size->height + 4;
        }
        return Ok(Size { width, rstd::min(limits.max_height.unwrap_or(height), rstd::cmp::max(height, limits.min_height)) });
    }

    auto arrange(LayoutArrangeContext &context, Size size) -> Result<empty, UiError> {
        Scalar y {};
        for (usize i {}; i < context.child_count(); ++i) {
            auto child = context.desired_child(i);
            if (child.is_err())
                return Err(child.unwrap_err());
            const auto inset = context.child_parent_data(i, chip_inset);
            const auto at_end = context.child_parent_data(i, chip_at_end);
            const auto offset = inset ? *inset : 0;
            const auto x = at_end && *at_end ? size.width - child->width - offset : offset;
            auto placed = context.arrange_child(i, { x, y, child->width, child->height });
            if (placed.is_err())
                return placed;
            y += child->height + 4;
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
        auto body = cx::stack({ .align = { .x = cx::Align::Center, .y = cx::Align::Center } }, { button_label(text, on_accent) })
                        .hit_self(false)
                        .modifier(cx::Modifier {}.size(96, 34).then(shared.then(cx::parent_data(chip_at_end, end)).then(cx::parent_data(chip_inset, inset))));
        return cx::provide({ local_chip_color.provides(color) }, rstd::move(body));
    };
    auto pair = layout_part(ChipLayout {}, cx::elements({
                                               chip("Blue"_str, accent, at_end, 4),
                                               chip("White"_str, foreground, !at_end, 8),
                                           }))
                    .hit_self(false)
                    .modifier(cx::Modifier {}.width(cx::Fill));
    auto swap = action_button("Swap positions"_str, false, [swapped, at_end] {
                    (void)swapped.set(!at_end);
                }).modifier(cx::Modifier {}.width(128));
    auto title = label("Modifier context"_str, 17, foreground, true);
    auto head = width >= 332 ? split(rstd::move(title), rstd::move(swap)) : cx::column({ .gap = 8 }, { rstd::move(title), rstd::move(swap) });
    return panel_column(cx::elements({ rstd::move(head), rstd::move(pair) }), 16, 180);
}

[[vui::compose]]
auto input_panel(const TextEdit &edit, Scalar width, cx::Borrowed<state::Cell<bool>> dialog_open) -> cx::Element {
    auto state = cx::state(CaptureDemoState {});
    const auto view = state.get();
    auto drag = cx::stack({ .modifier = cx::Modifier {}.width(cx::Fill).height(40).background(view.dragging ? pressed_surface : field_surface, 8).padding(10), .align = { .y = cx::Align::Center } }, { meter_track(view.position, false, 18) });
    if (view.capture)
        drag = rstd::move(drag).behavior(DragCapture { state });
    auto field = [](cx::Element content, ref<str> name, bool on, unsigned count, ref<str> key) {
        auto status = rstd::format("{} · {}", on ? "On"_str : "Off"_str, count);
        auto right = cx::row({ .gap = 8, .align = cx::Align::Center }, { label(status.as_str(), 12, muted), keycap(key) });
        return cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 10 }, { rstd::move(content), split(label(name, 13, muted), rstd::move(right), 24) });
    };
    auto left = field(text_input(edit), "Observer"_str, view.observe, view.observer_cancels, "Ctrl O"_str);
    auto right = field(rstd::move(drag), "Drag capture"_str, view.capture, view.drag_cancels, "Ctrl D"_str);
    auto fields = paired(width) ? cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = panel_gap + 2 * panel_padding },
                                          { cx::row_item({ .weight = 1 }, rstd::move(left)), cx::row_item({ .weight = 1 }, rstd::move(right)) })
                                : cx::column({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 16 }, { rstd::move(left), rstd::move(right) });
    auto title = label("Text input"_str, 17, foreground, true);
    if (width < 366)
        title = split(rstd::move(title), action_button("Open dialog"_str, true, [dialog_open] {
                                             dialog_open->set(true).unwrap();
                                         }).modifier(cx::Modifier {}.width(108)));
    return panel_column(cx::elements({ rstd::move(title), rstd::move(fields).behavior(CaptureShortcuts { state, view.observe }) }));
}
} // namespace

auto controls_actions(cx::State<ControlSettings> settings, cx::Borrowed<state::Cell<bool>> dialog_open, const TextEdit &edit, Scalar width) -> cx::Element {
    auto reset = action_button("Reset"_str, false, [settings, edit = edit.clone()]() mutable {
                     settings.set(ControlSettings {}).unwrap();
                     edit.set_text(""_str).unwrap();
                 }).modifier(cx::Modifier {}.width(66));
    if (width < 366)
        return reset;
    auto open = action_button("Open dialog"_str, true, [dialog_open] {
                    dialog_open->set(true).unwrap();
                },
                              true,
                              { .focus_on_press = true })
                    .modifier(cx::Modifier {}.width(108));
    return cx::row({ .gap = 10 }, { rstd::move(reset), rstd::move(open) });
}

[[vui::compose]]
auto controls(cx::State<ControlSettings> settings, cx::Borrowed<state::Cell<bool>> dialog_open, const TextEdit &edit, PageLayout page) -> cx::Element {
    const auto width = page.width;
    const auto span = panel_width(width);
    const auto view = settings.get();

    Vec<ChoiceItem> quality_choices;
    for (unsigned i {}; i < 3; ++i) {
        quality_choices.push({ qualities[i], [settings, i] {
                                  settings
                                      .update([i](ControlSettings current) {
                                          current.quality = i;
                                          return current;
                                      })
                                      .unwrap();
                              },
                               true,
                               view.quality == i });
    }
    auto quality = select_menu("Quality"_str, qualities[view.quality], rstd::move(quality_choices), true);
    auto head = [](ref<str> name) {
        return cx::row({ .modifier = cx::Modifier {}.height(26), .align = cx::Align::Center }, { label(name, 17, foreground, true) });
    };
    const Scalar preview_height = paired(width) && span < 400 ? 123 : 103;
    auto adjustments = panel_column(cx::elements({ head("Adjustments"_str),
                                                   cx::column({ .modifier = cx::Modifier {}.width(cx::Fill).height(preview_height + 36 + panel_gap), .arrangement = MainAxisArrangement::SpaceBetween },
                                                              { power_input(view.power, settings), output_meter(view.power) }),
                                                   divider(),
                                                   split(label("Quality"_str), rstd::move(quality)) }));
    auto input = input_panel(edit, width, dialog_open);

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
    for (unsigned i {}; i < 3; ++i) {
        modes.push(toggle_control(difficulties[i], view.difficulty == i, SemanticsRole::RadioButton, [settings, i] {
                       settings
                           .update([i](ControlSettings current) {
                               current.difficulty = i;
                               return current;
                           })
                           .unwrap();
                   }).key(cx::Key { i + 1 }));
    }

    auto preview = cx::native(LayoutKind::Leaf).hit_test_visible(false).modifier(cx::Modifier {}.width(cx::Fill).height(preview_height)).behavior(PreviewPaint { view });
    auto mode_row = cx::row({ .gap = span >= 390 ? 14. : 6., .align = cx::Align::Center }, rstd::move(modes));
    auto difficulty = span >= 340 ? split(label("Difficulty"_str), rstd::move(mode_row))
                                  : cx::column({ .gap = 6 }, { label("Difficulty"_str), rstd::move(mode_row) });
    auto selection = panel_column(cx::elements({ head("Selection"_str), rstd::move(preview), split(rstd::move(effects), rstd::move(grid)), divider(), rstd::move(difficulty) }));
    Vec<cx::Element> items;
    items.push(panel_pair(width, rstd::move(adjustments), rstd::move(selection)));
    items.push(rstd::move(input));
    items.push(panel_pair(width, modifier_order_panel(span), modifier_context_panel(span)));
    return page.scroll(cx::column({ .gap = panel_gap }, rstd::move(items)));
}

[[vui::compose]]
auto controls_dialog(cx::Borrowed<state::Cell<bool>> shown, state::Value<Insets> insets, const TextEdit &edit)
    -> cx::Element {
    const auto open = cx::read(shown->value());
    if (!open)
        return cx::Stack {}.style(NodeStyleBuilder {}.hit_self(false).build());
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
    auto body = cx::column({ .modifier = cx::Modifier {}.width(380).padding(24), .gap = 16 }, { label("Clear text?"_str, 21, foreground, true), label(can_clear ? "This will remove the entered text."_str : "The text field is empty."_str, 14, muted), cx::row({ .modifier = cx::Modifier {}.width(cx::Fill), .gap = 10, .arrangement = MainAxisArrangement::End }, { rstd::move(cancel), rstd::move(clear) }) });
    auto panel = cx::with_semantics(glass(cx::elements({ rstd::move(body) }), GlassSurface::Floating, 16),
                                    { .role = SemanticsRole::Dialog, .label = "Clear text?"_Str });
    cx::PopupOptions options;
    options.initial_focus = Some(rstd::move(cancel_ref));
    options.backdrop = { 0, 0, 0, .46f };
    options.content_insets = area;
    return cx::dialog(
        rstd::move(panel),
        [shown](PopupCloseReason) {
            shown->set(false).unwrap();
        },
        rstd::move(options));
}

} // namespace examples::gallery::detail
