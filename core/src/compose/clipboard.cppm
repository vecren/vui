module;
#include <rstd/macro.hpp>

export module vui.compose:clipboard;
import :callables;
import :controls;
import :element;
import :modifier.element;
import :modifier.node;
import :types;
import vui;

using namespace rstd::prelude;
using rstd::rc::Weak;

namespace vui::compose {
export using ClipboardWriteCompletion = Action<void(Result<empty, ClipboardError>)>;

namespace {
struct ClipboardButtonNode {
    String text;
    ClipboardWriteCompletion complete;
    ClipboardScope scope;
    struct Pending {
        Serial id;
        ClipboardWriteCompletion complete;
    };
    Option<Pending> pending;

    void finish(Result<empty, ClipboardError> result) {
        const auto callback = pending ? pending->complete : complete;
        pending = None();
        callback(rstd::move(result));
    }

    void click(EventContext &context, const ClickEvent &) {
        pending = None();
        auto request = context.request_clipboard_write(text.as_str(), scope);
        if (!request)
            finish(Err(request.unwrap_err()));
        else if (request->result.is_pending())
            pending = Some(Pending { request->id, complete });
        else
            finish(Ok(empty {}));
    }

    void receipt(EventContext &, const RoutedEvent &event) {
        if (!pending || pending->id != event.input.clipboard_request)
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
        bindings.push(rstd_try(bind(EventType::PointerDown, [](ClipboardButtonNode &state, EventContext &native, const RoutedEvent &event) {
            if (state.scope == ClipboardScope::Source && event.input.button == PointerButton::Primary)
                native.retain_focus_on_pointer_press();
        })));
        bindings.push(rstd_try(
            bind(EventType::ClipboardWriteResult,
                 [](ClipboardButtonNode &state, EventContext &native, const RoutedEvent &event) {
                     state.receipt(native, event);
                 })));
        bindings.push(rstd_try(bind(EventType::FocusLost, [](ClipboardButtonNode &state, EventContext &, const RoutedEvent &) {
            if (state.scope == ClipboardScope::Focus && state.pending)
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
    ClipboardScope scope;

    auto create() const -> ComposeResult<Node> { return Ok(Node { text.clone(), complete, scope }); }

    auto update(Node &state, BehaviorContext &) const -> ComposeResult<empty> {
        if (state.text != text || state.scope != scope) {
            state.pending = None();
            state.scope = scope;
            state.text = text.clone();
        }
        state.complete = complete;
        return Ok(empty {});
    }
};
} // namespace

// Decorates the existing Button node. Success denotes clipboard ownership, not a paste.
export auto with_clipboard_write(Element button, String text, ClipboardWriteCompletion complete,
                                 ClipboardScope scope = ClipboardScope::Source) -> Element {
    return rstd::move(button).behavior(ClipboardButton { rstd::move(text), rstd::move(complete), scope });
}
} // namespace vui::compose
