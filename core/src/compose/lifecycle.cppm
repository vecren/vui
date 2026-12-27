export module vui.compose:lifecycle;
import :inputs;
import :compiler;
import :callables;
import :runtime;
import :saveable;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T>
struct Initialized {
    using Type = T;
};
template <class T>
struct Initialized<ComposeResult<T>> {
    using Type = T;
};
template <class F>
using InitialValue = typename Initialized<rstd::mtp::rm_cvf<decltype(rstd::mtp::declval<F &>()())>>::Type;

template <class F>
using RememberedValue = StoredParameter<InitialValue<F>>;

template <class F>
auto owning_initializer(F make) {
    using Traits = InputTraits<InitialValue<F>>;
    return [make = rstd::move(make)]() mutable -> ComposeResult<RememberedValue<F>> {
        if constexpr (rstd::mtp::same_as<decltype(make()), ComposeResult<InitialValue<F>>>) {
            auto value = make();
            if (value.is_err())
                return Err(value.unwrap_err());
            return Ok(Traits::capture(value.unwrap()));
        } else {
            return Ok(Traits::capture(make()));
        }
    };
}

template <class T, class F>
auto initializer(F make) {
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
auto remember_ref(EffectKeys keys, F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(scope->template remember<T>(scope->slot(site.id), rstd::move(keys), compiler::initializer<T>(rstd::move(make))),
                   site.source);
}
template <class T, class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember_ref(F make, CallSite site = {}) -> Remembered<T> {
    return remember_ref<T>(EffectKeys {}, rstd::move(make), site);
}
template <class T, class K, class F>
    requires rstd::mtp::same_as<K, Key>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember_ref(K key, EffectKeys keys, F make, CallSite site = {}) -> Remembered<T> {
    auto *scope = compiler::context(site);
    return require(scope->template remember<T>(scope->slot(rstd::move(key)), rstd::move(keys), compiler::initializer<T>(rstd::move(make))),
                   site.source);
}
template <class T, class K, class F>
    requires rstd::mtp::same_as<K, Key>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember_ref(K key, F make, CallSite site = {}) -> Remembered<T> {
    return remember_ref<T>(rstd::move(key), EffectKeys {}, rstd::move(make), site);
}

template <class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(EffectKeys keys, F make, CallSite site = {}) -> compiler::RememberedValue<F> {
    using T = compiler::RememberedValue<F>;
    auto memory = remember_ref<T>(rstd::move(keys), compiler::owning_initializer(rstd::move(make)), site);
    return compiler::retain<T>(*require(memory.get(), site.source));
}
template <class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto remember(F make, CallSite site = {}) -> compiler::RememberedValue<F> {
    return remember(EffectKeys {}, rstd::move(make), site);
}

template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto snapshot(vui::state::Value<T> value, CallSite site = {}) -> vui::state::ValueSnapshot<T> {
    return require(compiler::context(site)->read(value), site.source);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto snapshot(const State<T> &state, CallSite site = {}) -> vui::state::ValueSnapshot<T> {
    return snapshot(state.value(), site);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto snapshot(const CompositionLocal<T> &local, CallSite site = {}) -> LocalSnapshot<T> {
    return require(compiler::context(site)->read(local), site.source);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(vui::state::Value<T> value, CallSite site = {}) -> typename InputTraits<T>::Stored {
    return require(compiler::context(site)->read_value(value), site.source);
}
template <class... Params>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(vui::state::KeyedStore<Params...> &store, const typename vui::state::KeyedStore<Params...>::Key &key,
          CallSite site = {}) -> typename vui::state::KeyedStore<Params...>::Record {
    auto held = require(compiler::context(site)->read(store, key), site.source);
    return held.value();
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(const State<T> &state, CallSite site = {}) -> typename InputTraits<T>::Stored {
    return read(state.value(), site);
}
template <class T>
auto State<T>::get(CallSite site) const -> typename InputTraits<T>::Stored {
    return read(*this, site);
}
template <class T>
[[clang::annotate("vui.compose.hook.v2")]]
auto read(const CompositionLocal<T> &local, CallSite site = {}) -> typename InputTraits<T>::Stored {
    return snapshot(local, site).owned();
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
concept CommitCallback = EventCallback<F, CommittedContext &> || EventCallback<F>;

namespace compiler {
inline auto with_source(ComposeError error, rstd::source_location source) -> ComposeError {
    if (!error.source.line())
        error.source = source;
    return error;
}
template <class F>
auto commit_callback(F action, rstd::source_location source) {
    return [action = rstd::move(action), source](CommittedContext &context) mutable -> ComposeResult<empty> {
        auto invoke = [&]() -> decltype(auto) {
            if constexpr (EventCallback<F, CommittedContext &>)
                return action(context);
            else
                return action();
        };
        try {
            if constexpr (rstd::mtp::same_as<decltype(invoke()), void>) {
                invoke();
            } else {
                ComposeResult<empty> result = invoke();
                if (result.is_err())
                    return Err(with_source(result.unwrap_err(), source));
            }
        } catch (ComposeError &error) {
            return Err(with_source(rstd::move(error), source));
        }
        return Ok(empty {});
    };
}
}
template <CommitCallback F>
[[clang::annotate("vui.compose.hook.v2")]]
void on_commit(
    [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F action,
    CallSite site = {}) {
    compiler::context(site)->on_commit(compiler::commit_callback(rstd::move(action), site.source));
}
template <CommitCallback F>
[[clang::annotate("vui.compose.hook.v2")]]
void on_change(
    EffectKeys keys,
    [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F action,
    CallSite site = {}) {
    auto *scope = compiler::context(site);
    require(scope->on_change(scope->slot(site.id), rstd::move(keys), compiler::commit_callback(rstd::move(action), site.source)),
            site.source);
}
template <class F>
[[clang::annotate("vui.compose.hook.v2")]]
auto effect(
    EffectKeys keys,
    [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F start,
    CallSite site = {}) -> void {
    auto *scope = compiler::context(site);
    require(scope->effect(
                scope->slot(site.id),
                rstd::move(keys),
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
#if !__is_target_os(unknown)
template <class F>
    requires rstd::mtp::same_as<rstd::mtp::invoke_result_t<F &>, rstd::async::coro<void>>
[[clang::annotate("vui.compose.hook.v2")]]
void launched_effect(
    EffectKeys keys,
    [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F start,
    CallSite site = {}) {
    auto *scope = compiler::context(site);
    require(scope->effect(
                scope->slot(site.id),
                rstd::move(keys),
                [signal = scope->signal(), start = rstd::move(start)](CommittedContext &context) mutable -> ComposeResult<EffectLease> {
                    auto owner = signal.upgrade();
                    if (!owner || owner->get()->closed)
                        return Err(ComposeError(ComposeStage::Closed));
                    auto task = context.session().spawn_local_with(rstd::move(start));
                    if (!task)
                        return Err(ComposeError(ComposeStage::Effect, Some(task.unwrap_err())));
                    auto id = new_session();
                    owner->get()->launched.insert(id, rstd::async::AbortOnDropHandle<void>(task.unwrap()));
                    return Ok(EffectLease([signal = signal.clone(), id] {
                        if (auto current = signal.upgrade())
                            (void)current->get()->launched.remove(id);
                    }));
                },
                site.source),
            site.source);
}
#endif
} // namespace vui::compose
