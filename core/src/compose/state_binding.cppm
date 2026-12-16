export module vui.compose:state_binding;
import :inputs;
import :element;
import :modifier.element;
import :modifier.node;
import :runtime;
import :types;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T, class F, class Read = empty>
struct ObserveNode {
    static constexpr bool tracked = !rstd::mtp::same_as<Read, empty>;
    using Source = rstd::mtp::cond<tracked, Rc<Read>, state::Value<T>>;
    using Handle = rstd::mtp::cond<tracked, ReadBinding, StateBinding<T>>;
    struct Node {
        Source source;
        EffectKeys refresh;
        Rc<F> apply;
        Weak<Node> receiver;
        Option<Handle> binding;
        bool attached {};

        auto connect(const Source &next_source, BehaviorContext &context, bool refresh_changed) -> ComposeResult<empty> {
            if constexpr (!tracked) {
                if (!next_source.id().graph) {
                    binding = None();
                    return Ok(empty {});
                }
            }
            const auto binding_error = [](StateBindingError error) {
                if (error.state)
                    return state_error(*error.state);
                return ComposeError(ComposeStage::Effect, error.ui);
            };
            if (binding && binding->alive()) {
                auto changed = [&] {
                    if constexpr (tracked)
                        return binding->refresh(refresh_changed);
                    else
                        return binding->replace_source(next_source);
                }();
                if (changed.is_err())
                    return Err(binding_error(changed.unwrap_err()));
                return Ok(empty {});
            }

            const auto target = context.target();
            auto mount = context.document().mount_state(target);
            if (mount.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(mount.unwrap_err())));
            auto update_node = [receiver = receiver, target, generation = mount->generation](StateUpdateContext &update,
                                                                                             const T &value) -> Result<empty, UiError> {
                auto state = receiver.upgrade();
                if (!state || !state->get()->attached)
                    return Ok(empty {});
                const auto mounted = update.document().mount_state(target);
                if (!mounted || !mounted->mounted || mounted->generation != generation)
                    return Ok(empty {});
                auto apply = state->get()->apply;
                return (*apply.get())(update, target, value);
            };
            auto &bindings = context.session().state_bindings();
            auto bound = [&] {
                if constexpr (tracked) {
                    auto read = [receiver = receiver]() -> Result<T, state::StateError> {
                        auto node = receiver.upgrade();
                        if (!node || !node->get()->attached)
                            return Err(state::StateError::SourceGone);
                        auto current = node->get()->source;
                        return (*current.get())();
                    };
                    return bindings.watch_reads(rstd::move(read), rstd::move(update_node));
                } else {
                    return bindings.watch(next_source, rstd::move(update_node));
                }
            }();
            if (bound.is_err())
                return Err(binding_error(bound.unwrap_err()));
            binding = Some(bound.unwrap());
            return Ok(empty {});
        }

        auto attach(BehaviorContext &context, Weak<Node> weak) -> ComposeResult<EffectLease> {
            receiver = weak;
            auto connected = connect(source, context, true);
            if (connected.is_err())
                return Err(connected.unwrap_err());
            attached = true;
            return Ok(EffectLease([receiver = rstd::move(weak)] {
                if (auto state = receiver.upgrade()) {
                    state->get()->attached = false;
                    state->get()->binding = None();
                }
            }));
        }
    };
    Source source;
    EffectKeys refresh;
    Rc<F> apply;

    auto create() const -> ComposeResult<Node> { return Ok(Node { .source = source, .refresh = refresh, .apply = apply }); }

    auto update(Node &state, BehaviorContext &context) const -> ComposeResult<empty> {
        const bool refresh_changed = state.refresh != refresh;
        bool changed = refresh_changed;
        if constexpr (tracked)
            changed |= state.source.get() != source.get();
        else
            changed |= state.source.id() != source.id();
        if (state.attached && changed) {
            auto connected = state.connect(source, context, refresh_changed);
            if (connected.is_err())
                return Err(connected.unwrap_err());
        }
        state.source = source;
        state.refresh = refresh;
        state.apply = apply;
        return Ok(empty {});
    }
};
}

// Applies a state value to a mounted root without subscribing its composition.
// An empty source pauses observation; changing the source or refresh keys reapplies its value.
template <class T, class F>
auto observe_node(state::Value<T> source, [[clang::annotate("vui.compose.deferred.v2")]] F apply,
                  EffectKeys refresh = {}) -> BehaviorDeclaration {
    return BehaviorDeclaration(compiler::ObserveNode<T, F> {
        source,
        rstd::move(refresh),
        rstd::rc::make_rc<F>(rstd::move(apply)) });
}
template <class T, class F>
auto observe_node(Element element, state::Value<T> source,
                  [[clang::annotate("vui.compose.deferred.v2")]] F apply, EffectKeys refresh = {}) -> Element {
    return rstd::move(element).behavior(observe_node(source, rstd::move(apply), rstd::move(refresh)));
}

// Re-read changed captures even if their projections compare equal. Apply runs outside read tracking.
template <StateProjection Read, class F>
auto observe_node([[clang::annotate("vui.compose.deferred.v2")]] Read read,
                  [[clang::annotate("vui.compose.deferred.v2")]] F apply, EffectKeys refresh = {}) -> BehaviorDeclaration {
    using T = typename decltype(read())::value_type;
    return BehaviorDeclaration(compiler::ObserveNode<T, F, Read> {
        rstd::rc::make_rc<Read>(rstd::move(read)),
        rstd::move(refresh),
        rstd::rc::make_rc<F>(rstd::move(apply)) });
}
template <StateProjection Read, class F>
auto observe_node(Element element,
                  [[clang::annotate("vui.compose.deferred.v2")]] Read read,
                  [[clang::annotate("vui.compose.deferred.v2")]] F apply, EffectKeys refresh = {}) -> Element {
    return rstd::move(element).behavior(observe_node(rstd::move(read), rstd::move(apply), rstd::move(refresh)));
}
} // namespace vui::compose
