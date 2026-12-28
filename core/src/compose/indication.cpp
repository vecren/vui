module vui.compose;
import :indication;
import :controls;
import :modifier.value;
import :modifier.node;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::rc::Weak;

namespace vui::compose {
namespace {
struct IndicationNode {
    ButtonStyle style;
    Serial duration;
    bool overlay;
    OptionalNodeRef press_source;
    UiSession *session {};
    UiId host, active;
    Weak<IndicationNode> receiver;
    Binding button;
    MotionRegistration driver;
    bool hovered {}, pressed {};
    Scalar value {}, from {};
    Option<Serial> started;

    auto target() const -> Scalar { return pressed ? 1 : 0; }
    void set_pressed(bool next);
    auto sample(MotionContext &clock) -> Result<MotionStatus, MotionError> {
        if (!session || !clock.invalidate_paint(host))
            return Err(MotionError::Unavailable);
        const auto now = clock.now_ns();
        if (!started)
            started = Some(Serial(now));
        const auto elapsed = now >= *started ? now - *started : Serial {};
        if (elapsed >= duration || value == target()) {
            value = target();
            return Ok(MotionStatus::Idle);
        }
        const auto remaining = 1 - Scalar(elapsed) / Scalar(duration);
        value = target() + (from - target()) * remaining * remaining;
        if (!clock.request_frame())
            return Err(MotionError::Unavailable);
        return Ok(MotionStatus::Running);
    }

    auto bind_button() -> ComposeResult<empty> {
        auto &document = session->document();
        active = host;
        auto reference = press_source.get();
        if (reference) {
            auto id = reference->id();
            if (!id)
                return Err(id.unwrap_err());
            active = *id;
        }
        auto source = document.state<ButtonState>(active);
        if (!source) {
            if (overlay && !reference)
                return Ok(empty {});
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::InvalidId)));
        }
        auto subscription = source->bind_status_changed(document.bindings(), receiver.clone(), [](IndicationNode &node, UiDocument &ui, UiId id, const ButtonStatus &state) {
            const bool over = id == node.host ? state.hovered : node.hovered;
            if (node.hovered != over || node.pressed != state.pressed) {
                node.hovered = over;
                node.set_pressed(state.pressed);
                (void)ui.invalidate_paint(node.host);
            }
        });
        if (!subscription)
            return Err(ComposeError(ComposeStage::Effect, Some(UiError::Limit)));
        button = subscription.unwrap();
        const auto status = source->status();
        if (active == host)
            hovered = status.hovered;
        pressed = status.pressed;
        value = target();
        return Ok(empty {});
    }

    auto attach(BehaviorContext &context, Weak<IndicationNode> weak) -> ComposeResult<EffectLease> {
        session = &context.session();
        host = context.target();
        receiver = weak.clone();
        auto bound = bind_button();
        if (!bound)
            return Err(bound.unwrap_err());
        Vec<Binding> bindings;
        if (!context.document().state<ButtonState>(host)) {
            auto handler = [](IndicationNode &node, EventContext &, const RoutedEvent &event) {
                if (event.input.pointer_kind == PointerKind::Touch)
                    return;
                const bool over = event.input.type == EventType::PointerEnter;
                if (node.hovered != over) {
                    node.hovered = over;
                    (void)node.session->document().invalidate_paint(node.host);
                }
            };
            for (auto type : { EventType::PointerEnter, EventType::PointerLeave }) {
                auto registration = session->input().bind_on(host, type, weak.clone(), handler, RoutePhase::Target);
                if (!registration)
                    return Err(ComposeError(ComposeStage::Effect));
                bindings.push(registration.unwrap());
            }
        }
        return Ok(EffectLease([weak, bindings = rstd::move(bindings)]() mutable {
            for (auto &binding : bindings)
                binding.disconnect();
            if (auto live = weak.upgrade()) {
                auto &node = *live->get();
                node.button.disconnect();
                node.driver.binding.disconnect();
                node.session = nullptr;
                node.hovered = node.pressed = false;
                node.value = 0;
            }
        }));
    }

    auto draw(ModifierDrawContext &context) -> Result<empty, UiError> {
        if (overlay) {
            auto content = context.draw_content();
            if (!content)
                return content;
        }
        if (session) {
            auto &paint = context.paint();
            ButtonStatus status { .hovered = hovered };
            if (!overlay) {
                if (auto *button = session->document().state<ButtonState>(host))
                    status = button->visual_status(session->input(), host);
                status.pressed = false;
            }
            if (pressed && !Button::status(session->document(), active).unwrap_or(ButtonStatus {}).pressed) {
                pressed = false;
                value = 0;
            }
            const auto base = style.background(status);
            const auto color = value == 0 ? base : value == 1 ? style.pressed
                                                              : AnimationValue::Tint(base).interpolate(AnimationValue::Tint(style.pressed), value).unwrap().as_Tint().value;
            const auto size = paint.size();
            if (color.a > 0)
                paint.canvas().rect({ 0, 0, size.width, size.height }, color, style.radius);
        }
        if (overlay)
            return Ok(empty {});
        return context.draw_content();
    }
};
}
}

namespace rstd {
template <>
struct Impl<vui::DrawModifier, vui::compose::IndicationNode> : ImplBase<vui::compose::IndicationNode> {
    auto draw(vui::ModifierDrawContext &context) -> Result<empty, vui::UiError> { return self().draw(context); }
};
template <>
struct Impl<vui::MotionDriver, vui::compose::IndicationNode> : ImplBase<vui::compose::IndicationNode> {
    auto sample(vui::MotionContext &context, vui::FrameTiming) -> Result<vui::MotionStatus, vui::MotionError> {
        return self().sample(context);
    }
};
}

namespace vui::compose {
namespace {
void IndicationNode::set_pressed(bool next) {
    if (pressed == next)
        return;
    pressed = next;
    // Keep a short tap visible even if both events arrive before the same frame.
    if (next && value < .28)
        value = .28;
    from = value;
    started = None();
    if (duration && value != target()) {
        auto &motion = session->motion();
        if (!driver.binding.alive()) {
            auto registration = motion.bind(receiver.clone(), { .notify_end = false });
            if (registration)
                driver = registration.unwrap();
        }
        if (driver.binding.alive() && motion.request(driver.id))
            return;
    }
    value = target();
}

struct Indication {
    using Node = IndicationNode;
    ButtonStyle style;
    Serial duration;
    bool overlay;
    OptionalNodeRef press_source;
    auto operator==(const Indication &) const -> bool = default;
    auto create() const -> ComposeResult<Node> { return Ok(Node { style, duration, overlay, press_source }); }
    auto update(Node &node, BehaviorContext &) const -> ComposeResult<empty> {
        node.style = style;
        node.duration = duration;
        node.overlay = overlay;
        if (node.press_source != press_source) {
            node.press_source = press_source;
            node.button.disconnect();
            node.driver.binding.disconnect();
            node.pressed = false;
            node.value = 0;
            if (node.session)
                return node.bind_button();
        }
        return Ok(empty {});
    }
};
}

auto button_background(ButtonStyle style, Serial press_duration_ns) -> Modifier {
    return Modifier {}.then(Indication { style, press_duration_ns, false });
}

auto interaction_layer(InteractionLayer style) -> Modifier {
    const ButtonStyle colors { .normal = { 0, 0, 0, 0 }, .pressed = style.pressed, .radius = style.radius, .hovered = Some(Color(style.hovered)) };
    return Modifier {}.then(Indication { colors, style.press_duration_ns, true, rstd::move(style.press_source) });
}
}
