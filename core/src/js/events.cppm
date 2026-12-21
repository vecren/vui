export module vui.js:events;
import :engine;
import :native;
import vui.compose;
import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
struct Callback : BoundCallback {
    Callback(const Props &props, ref<str> key, cx::CompositionContext &scope)
        : BoundCallback(props, key, props.get(key), false, scope) {}
    auto invoke(auto arguments) const -> bool {
        if (!active())
            return false;
        try {
            auto &vm = *owner.get();
            auto value = arguments(vm);
            auto result = vm.call(function.value(), { value.value() });
            auto answer = result.value();
            return answer.is_Boolean() && answer.as_Boolean().value;
        } catch (cx::ComposeError &failure) {
            failure.stage = cx::ComposeStage::Action;
            report(rstd::move(failure));
            return true;
        }
    }
    void notify(bool value) const {
        invoke([&](Engine &vm) {
            return vm.pin(Value::Boolean(value));
        });
    }
};

auto with_hover(cx::Element, const Props &, cx::CompositionContext &) -> cx::Element;
auto input_events(const Props &, cx::CompositionContext &) -> cx::Modifier;
auto button_style(const Props &) -> ButtonStyle;
auto clipboard(cx::Element, const Props &, cx::CompositionContext &) -> cx::Element;
auto animated(const Props &, cx::CompositionContext &) -> cx::Element;
}

namespace vui::js::detail {
namespace {
auto key_name(Key key) -> ref<str> {
    static constexpr ref<str> keys[] = {
        "Unknown"_str,
        "Tab"_str,
        "Enter"_str,
        "Space"_str,
        "Escape"_str,
        "ArrowLeft"_str,
        "ArrowRight"_str,
        "ArrowUp"_str,
        "ArrowDown"_str,
        "Home"_str,
        "End"_str,
        "PageUp"_str,
        "PageDown"_str,
        "A"_str,
        "B"_str,
        "C"_str,
        "D"_str,
        "E"_str,
        "F"_str,
        "G"_str,
        "H"_str,
        "I"_str,
        "J"_str,
        "K"_str,
        "L"_str,
        "M"_str,
        "N"_str,
        "O"_str,
        "P"_str,
        "Q"_str,
        "R"_str,
        "S"_str,
        "T"_str,
        "U"_str,
        "V"_str,
        "W"_str,
        "X"_str,
        "Y"_str,
        "Z"_str,
        "Backspace"_str,
        "Delete"_str,
        "F4"_str,
        "Back"_str,
        "Cancel"_str,
        "Close"_str,
        "Exit"_str,
        "F10"_str,
        "Menu"_str
    };
    constexpr auto count = sizeof(keys) / sizeof(keys[0]);
    static_assert(count == unsigned(Key::Menu) + 1);
    return keys[unsigned(key) < count ? unsigned(key) : 0];
}

template <EventType type>
struct Listener {
    using Node = Listener;
    Callback handler;
    auto create() const -> cx::ComposeResult<Node> { return Ok(Node { handler }); }
    auto update(Node &node, cx::BehaviorContext &) const -> cx::ComposeResult<empty> {
        node.handler = handler;
        return Ok(empty {});
    }
    auto attach(cx::BehaviorContext &context, rstd::rc::Weak<Node> receiver) -> cx::ComposeResult<cx::EffectLease> {
        auto connected = context.session().input().bind_on(context.target(), type, rstd::move(receiver), [](Node &node, EventContext &native, const RoutedEvent &event) {
            if constexpr (type == EventType::KeyDown || type == EventType::KeyUp) {
                bool consumed = node.handler.invoke([&](Engine &vm) {
                    const auto &key = event.input;
                    return frozen_record(vm, [&](auto define) {
                        define("key"_str, Value::String(name(key_name(key.key))));
                        define("repeat"_str, Value::Boolean(key.repeat));
                        define("shift"_str, Value::Boolean(key.modifiers.shift));
                        define("control"_str, Value::Boolean(key.modifiers.control));
                        define("alt"_str, Value::Boolean(key.modifiers.alt));
                        define("meta"_str, Value::Boolean(key.modifiers.meta));
                    });
                });
                if (consumed) {
                    native.prevent_default();
                    native.stop_propagation();
                }
            } else {
                if constexpr (type == EventType::PointerEnter || type == EventType::PointerLeave)
                    if (event.input.pointer_kind == PointerKind::Touch)
                        return;
                node.handler.notify(type == EventType::PointerEnter || type == EventType::FocusGained);
            }
        });
        if (!connected)
            return Err(cx::ComposeError(cx::ComposeStage::Effect));
        return Ok(cx::EffectLease([binding = connected.unwrap()]() mutable {
            binding.disconnect();
        }));
    }
};
}

auto with_hover(cx::Element node, const Props &props, cx::CompositionContext &scope) -> cx::Element {
    if (props.get("onHoverChange"_str).is_Undefined())
        return node;
    auto callback = Callback(props, "onHoverChange"_str, scope);
    return rstd::move(node).behavior(Listener<EventType::PointerEnter> { callback }).behavior(Listener<EventType::PointerLeave> { callback });
}

auto input_events(const Props &props, cx::CompositionContext &scope) -> cx::Modifier {
    cx::Modifier input;
    auto add = [&]<EventType... types>(ref<str> key) {
        if (!props.get(key).is_Undefined()) {
            auto callback = Callback(props, key, scope);
            ((input = rstd::move(input).then(Listener<types> { callback })), ...);
        }
    };
    add.template operator()<EventType::FocusGained, EventType::FocusLost>("onFocusChange"_str);
    add.template operator()<EventType::KeyDown>("onKeyDown"_str);
    add.template operator()<EventType::KeyUp>("onKeyUp"_str);
    return input;
}

auto button_style(const Props &props) -> ButtonStyle {
    ButtonStyle style;
    style.normal = prop_color(props, "background"_str, style.normal);
    style.pressed = prop_color(props, "pressedBackground"_str, style.pressed);
    style.focused = prop_color(props, "focusedBackground"_str, style.focused);
    style.radius = props.number("radius"_str, style.radius);
    if (!props.get("hoveredBackground"_str).is_Undefined())
        style.hovered = Some(rgb(props.number("hoveredBackground"_str)));
    return style;
}

auto clipboard(cx::Element button, const Props &props, cx::CompositionContext &scope) -> cx::Element {
    auto text = props.get("copyText"_str);
    auto report = !props.get("onCopyResult"_str).is_Undefined();
    if (text.is_Undefined()) {
        cx::require(!report, "onCopyResult requires copyText"_str);
        return button;
    }
    cx::require(text.is_String(), "copyText must be a string"_str);
    Option<Callback> complete;
    if (report)
        complete = Some(Callback(props, "onCopyResult"_str, scope));
    return cx::with_clipboard_write(rstd::move(button), text.as_String().value.to_utf8_lossy(), [complete = rstd::move(complete)](Result<empty, ClipboardError> result) {
        if (complete)
            complete->notify(result.is_ok());
    });
}

auto animated(const Props &props, cx::CompositionContext &scope) -> cx::Element {
    auto duration = props.number("durationMs"_str, 180);
    cx::require(duration <= 60000, "invalid transition duration"_str);
    cx::AnimatedContentOptions options;
    options.transition = Some(cx::TimedTransition {
        .visual = { .sample = [](const cx::TransitionSample &value) {
            return cx::TransitionFrame { .incoming = { .opacity = value.progress },
                                         .outgoing = { .opacity = 1 - value.progress } };
        } },
        .duration_ns = Serial(duration * 1000000) });
    if (!props.get("onEnd"_str).is_Undefined())
        options.on_end = [callback = Callback(props, "onEnd"_str, scope)](const cx::ContentTransitionEvent &event) {
            callback.notify(event.reason == AnimationEndReason::Finished);
        };
    return cx::animated_content(props.engine.get()->key(props.get("target"_str)), NativeProps(props).content(), options);
}
}
