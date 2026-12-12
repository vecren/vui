export module vui.compose:memo_action;
import :inputs;
import :callables;
import :lifecycle;
import :runtime;
import :types;
import vui;
using namespace rstd::prelude;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
struct MemoActionInput {
    CallSite site {};
    EffectKeys captures;
};

template <class... Values>
[[clang::annotate("vui.compose.memo-action-input.v1")]]
auto memo_action_input(CallSite site, Values... values) -> MemoActionInput {
    return { site, EffectKeys { values... } };
}
}

// Allows reuse when the plugin can key the closure solely by its captured values.
template <class Signature = void, class F>
[[clang::annotate("vui.compose.memo-action.v1")]]
auto memo_action([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback,
                 compiler::MemoActionInput input = {}) -> compiler::TargetAction<Signature, F> {
    using Callback = compiler::TargetAction<Signature, F>;
    auto *scope = compiler::current();
    if (!input.site.id || !scope)
        return Callback { rstd::move(callback) };
    auto saved = require(scope->template remember<Callback>(
                             scope->slot(input.site.id),
                             rstd::move(input.captures),
                             [&callback]() -> ComposeResult<Callback> {
                                 return Ok(Callback { rstd::move(callback) });
                             }),
                         input.site.source);
    return *require(saved.get(), input.site.source);
}
}
