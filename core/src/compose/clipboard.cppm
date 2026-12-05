module;
#include <rstd/macro.hpp>

export module vui.compose:clipboard;
import :callables;
import :controls;
import :element;
import :focus;
import :modifier.element;
import :modifier.node;
import :types;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Weak;

namespace vui::compose {
export using ClipboardWriteCompletion = Action<void(Result<empty, ClipboardError>)>;

namespace {
struct ClipboardButtonNode {
    String text;
    ClipboardWriteCompletion complete;
    Option<Serial> pending;

    void finish(Result<empty, ClipboardError> result) {
        pending = None();
        const auto callback = complete;
        callback(rstd::move(result));
    }

    void click(EventContext &context, const ClickEvent &) {
        if (pending)
            return;
        auto result = context.request_clipboard_write(text.as_str());
        if (result.is_ok()) {
            pending = Some(result.unwrap());
            return;
        }
        if (auto error = result.unwrap_err(); error == ClipboardError::Unsupported)
            finish(context.write_clipboard(text.as_str()));
        else
            finish(Err(error));
    }

    void receipt(EventContext &, const RoutedEvent &event) {
        if (pending != Some(Serial(event.input.clipboard_request)))
            return;
        if (event.input.clipboard_error)
            finish(Err(*event.input.clipboard_error));
        else
            finish(Ok(empty {}));
    }

    auto attach(BehaviorContext &context, Weak<ClipboardButtonNode> receiver) -> ComposeResult<EffectLease> {
        const auto id = context.target();
        auto &input = context.session().input();
        Vec<Binding> bindings;
        bindings.push(rstd_try(Button::bind_clicked(context.document(), id, receiver.clone(), [](ClipboardButtonNode &state, EventContext &native, const ClickEvent &event) {
                                   state.click(native, event);
                               }),
                               Err(ComposeError(ComposeStage::Effect, _e.ui))));
        auto bind = [&](EventType event, auto handler) -> ComposeResult<Binding> {
            auto installed = input.bind_on(id, event, receiver.clone(), handler);
            if (installed.is_err())
                return Err(ComposeError(ComposeStage::Effect));
            return Ok(rstd::move(installed).unwrap());
        };
        // Focus is committed after this event and before Button's release click.
        bindings.push(
            rstd_try(bind(EventType::PointerDown, [](ClipboardButtonNode &, EventContext &native, const RoutedEvent &event) {
                if (!native.default_prevented() &&
                    (event.input.button == PointerButton::Primary || event.input.pointer_kind == PointerKind::Touch))
                    (void)native.focus();
            })));
        bindings.push(rstd_try(
            bind(EventType::ClipboardWriteResult,
                 [](ClipboardButtonNode &state, EventContext &native, const RoutedEvent &event) {
                     state.receipt(native, event);
                 })));
        bindings.push(rstd_try(bind(EventType::FocusLost, [](ClipboardButtonNode &state, EventContext &, const RoutedEvent &) {
            if (state.pending)
                state.finish(Err(ClipboardError::Unavailable));
        })));
        return Ok(EffectLease([bindings = rstd::move(bindings)]() mutable {
            for (auto &binding : bindings)
                binding.disconnect();
        }));
    }
};

struct ClipboardButton {
    using Node = ClipboardButtonNode;
    String text;
    ClipboardWriteCompletion complete;

    auto create() const -> ComposeResult<Node> { return Ok(Node { text.clone(), complete }); }

    auto update(Node &state, BehaviorContext &) const -> ComposeResult<ModifierChange> {
        if (state.text != text) {
            state.pending = None();
            state.text = text.clone();
        }
        state.complete = complete;
        return Ok(ModifierChange::None);
    }
};
} // namespace

// Decorates the existing Button node. Success denotes clipboard ownership, not a paste.
export auto with_clipboard_write(Element button, String text, ClipboardWriteCompletion complete) -> Element {
    return focusable(rstd::move(button), Focusability::Always)
        .behavior(Key { "vui.clipboard.write"_str }, ClipboardButton { rstd::move(text), rstd::move(complete) });
}
} // namespace vui::compose
