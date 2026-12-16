export module vui.compose:produce_state;
import :compiler;
import :inputs;
import :runtime;
import :types;
import vui;
using namespace rstd::prelude;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T, class F>
auto start_state_producer(UiSession &session, const State<T> &state, rstd::rc::Weak<ComposeSignal> signal, F &start)
    -> ComposeResult<EffectLease> {
    auto apply = [state, signal = rstd::move(signal)](T value) -> Result<empty, UiError> {
        // Composition::close marks the signal before the next update releases its effects.
        auto owner = signal.upgrade();
        if (!owner || owner->get()->closed)
            return Ok(empty {});
        auto written = state.set(rstd::move(value));
        if (written.is_ok())
            return Ok(empty {});
        auto error = written.unwrap_err();
        using vui::state::StateError;
        if (error.stage == ComposeStage::Closed || error.state == Some(StateError::Closed) || error.state == Some(StateError::SourceGone))
            return Err(UiError::Cancelled);
        if (error.state == Some(StateError::WrongThread) || error.state == Some(StateError::Reentrant))
            return Err(UiError::Routing);
        if (error.state == Some(StateError::Capacity))
            return Err(UiError::Limit);
        return Err(error.ui.unwrap_or(UiError::InvalidValue));
    };
    auto opened = session.receiver<T>(rstd::move(apply), UiDelivery::Latest);
    if (opened.is_err())
        return Err(ComposeError(ComposeStage::Effect, Some(opened.unwrap_err())));
    auto receiver = opened.unwrap();
    auto started = [&]() -> ComposeResult<EffectLease> {
        try {
            using Return = decltype(start(receiver.sender()));
            if constexpr (rstd::mtp::same_as<Return, void>) {
                start(receiver.sender());
                return Ok(EffectLease {});
            } else if constexpr (rstd::mtp::same_as<Return, EffectLease>)
                return Ok(start(receiver.sender()));
            else
                return start(receiver.sender());
        } catch (ComposeError &error) {
            return Err(rstd::move(error));
        }
    }();
    if (started.is_err())
        return Err(started.unwrap_err());
    return Ok(EffectLease([receiver = rstd::move(receiver), producer = started.unwrap()]() mutable {
        receiver.disconnect();
        producer.close();
    }));
}
} // namespace compiler

// Each committed key change replaces both the initial value and the producer's destination.
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto produce_state(T initial, EffectKeys keys,
                   [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F start,
                   CallSite site = {}) -> vui::state::Value<T> {
    auto *scope = compiler::context(site);
    auto slot = scope->slot(site.id);
    auto local = require(scope->state(slot, keys, rstd::move(initial)), site.source);
    require(scope->effect(
                rstd::move(slot),
                rstd::move(keys),
                [local, signal = scope->signal(), start = rstd::move(start)](CommittedContext &context) mutable {
                    return compiler::start_state_producer(context.session(), local, signal, start);
                },
                site.source),
            site.source);
    return local.value();
}
} // namespace vui::compose
