export module vui.compose:lifecycle;
import :compiler;
import :runtime;
import :saveable;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
inline auto context(CallSite site, bool requires_site = true) -> CompositionContext * {
    require(!requires_site || site.id != 0, "compose hook requires compiler site"_str, site.source);
    auto *scope = current();
    require(scope != nullptr, "compose hook requires active evaluation"_str, site.source);
    return scope;
}
template <class T, class F> auto initializer(F make) {
    return [make = rstd::move(make)]() mutable -> ComposeResult<T> {
        if constexpr (rstd::mtp::same_as<decltype(make()), T>)
            return Ok(make());
        else
            return make();
    };
}
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto state(T initial, CallSite site = {}) -> State<T> {
    auto *scope = compiler::context(site);
    return require(scope->state(scope->slot(site.id), rstd::move(initial)), site.source);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto state(Key key, T initial, CallSite site = {}) -> State<T> {
    auto *scope = compiler::context(site);
    return require(scope->state(scope->slot(rstd::move(key)), rstd::move(initial)), site.source);
}
template <SaveableStateValue T>
[[clang::annotate("vui.compose.hook.v2")]]
auto saved_state(Key key, T initial, CallSite site = {}) -> State<T> {
    auto *scope = compiler::context(site);
    return require(scope->saved_state(scope->slot(rstd::move(key)), rstd::move(initial)), site.source);
}
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(EffectKeys keys, F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(
        scope->template remember<T>(scope->slot(site.id), rstd::move(keys), compiler::initializer<T>(rstd::move(make))),
        site.source);
}
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(scope->template remember<T>(scope->slot(site.id), compiler::initializer<T>(rstd::move(make))),
                   site.source);
}
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(Key key, EffectKeys keys, F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(scope->template remember<T>(scope->slot(rstd::move(key)), rstd::move(keys),
                                               compiler::initializer<T>(rstd::move(make))),
                   site.source);
}
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(Key key, F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(
        scope->template remember<T>(scope->slot(rstd::move(key)), compiler::initializer<T>(rstd::move(make))),
        site.source);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(vui::state::Value<T> value, CallSite site = {}) -> vui::state::ValueSnapshot<T> {
    return require(compiler::context(site)->read(value), site.source);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(const State<T> &state, CallSite site = {}) -> vui::state::ValueSnapshot<T> {
    return read(state.value(), site);
}
template <class T>
[[clang::annotate("vui.compose.read-local.v2")]]
auto read(const CompositionLocal<T> &local, CallSite site = {}) -> LocalSnapshot<T> {
    return require(compiler::context(site, false)->read(local), site.source);
}
[[clang::annotate("vui.compose.hook.v2")]]
inline auto node(CallSite site = {}) -> NodeRef {
    auto *scope = compiler::context(site);
    return require(scope->node(scope->slot(site.id)), site.source);
}
[[clang::annotate("vui.compose.hook.v2")]]
inline auto node(Key key, CallSite site = {}) -> NodeRef {
    auto *scope = compiler::context(site);
    return require(scope->node(scope->slot(rstd::move(key))), site.source);
}
[[clang::annotate("vui.compose.hook.v2")]]
inline auto group(Key key, CallSite site = {}) -> CompositionContext::GroupGuard {
    return compiler::context(site)->group(rstd::move(key), site.id, site.source);
}
template <class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto on_commit([[clang::annotate("vui.compose.deferred.v2")]] F action, CallSite site = {}) -> void {
    compiler::context(site)->on_commit(rstd::move(action));
}
template <class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto effect(EffectKeys keys, [[clang::annotate("vui.compose.deferred.v2")]] F start, CallSite site = {}) -> void {
    auto *scope = compiler::context(site);
    require(scope->effect(
                scope->slot(site.id), rstd::move(keys),
                [start = rstd::move(start)](CommittedContext &context) mutable -> ComposeResult<EffectLease> {
                    if constexpr (requires { start(context); }) {
                        if constexpr (rstd::mtp::same_as<decltype(start(context)), EffectLease>)
                            return Ok(start(context));
                        else
                            return start(context);
                    } else {
                        if constexpr (rstd::mtp::same_as<decltype(start()), EffectLease>)
                            return Ok(start());
                        else
                            return start();
                    }
                },
                site.source),
            site.source);
}
} // namespace vui::compose
