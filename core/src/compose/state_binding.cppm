export module vui.compose:state_binding;
import :element;
import :modifier.element;
import :modifier.node;
import :runtime;
import :types;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T, class F>
struct ObserveNode {
    struct Node {
        state::Value<T> source;
        EffectKeys refresh;
        Rc<F> apply;
        Weak<Node> receiver;
        Option<StateBinding<T>> binding;
        bool attached {};

        auto connect(state::Value<T> next_source, BehaviorContext &context) -> ComposeResult<empty> {
            if (!next_source.id().graph) {
                binding = None();
                return Ok(empty {});
            }
            const auto binding_error = [](StateBindingError error) {
                if (error.state)
                    return state_error(*error.state);
                return ComposeError(ComposeStage::Effect, error.ui);
            };
            if (binding && binding->alive()) {
                auto changed = binding->replace_source(next_source);
                if (changed.is_err())
                    return Err(binding_error(changed.unwrap_err()));
                return Ok(empty {});
            }

            const auto target = context.target();
            auto mount = context.document().mount_state(target);
            if (mount.is_err())
                return Err(ComposeError(ComposeStage::Effect, Some(mount.unwrap_err())));
            auto bound = context.session().state_bindings().watch(
                next_source,
                [receiver = receiver, target, generation = mount->generation](StateUpdateContext &update,
                                                                              const T &value)
                    -> Result<empty, UiError> {
                    auto state = receiver.upgrade();
                    if (!state || !state->get()->attached)
                        return Ok(empty {});
                    const auto mounted = update.document().mount_state(target);
                    if (!mounted || !mounted->mounted || mounted->generation != generation)
                        return Ok(empty {});
                    auto apply = state->get()->apply;
                    return (*apply.get())(update, target, value);
                });
            if (bound.is_err())
                return Err(binding_error(bound.unwrap_err()));
            binding = Some(bound.unwrap());
            return Ok(empty {});
        }

        auto attach(BehaviorContext &context, Weak<Node> weak) -> ComposeResult<EffectLease> {
            receiver = weak;
            auto connected = connect(source, context);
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
    state::Value<T> source;
    EffectKeys refresh;
    Rc<F> apply;

    auto create() const -> ComposeResult<Node> { return Ok(Node { .source = source, .refresh = refresh, .apply = apply }); }

    auto update(Node &state, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (state.attached && (state.source.id() != source.id() || state.refresh != refresh)) {
            auto connected = state.connect(source, context);
            if (connected.is_err())
                return Err(connected.unwrap_err());
        }
        state.source = source;
        state.refresh = refresh;
        state.apply = apply;
        return Ok(ModifierChange::None);
    }
};
}

// Applies a state value to a mounted root without subscribing its composition.
// An empty source pauses observation; changing the source or refresh keys reapplies its value.
template <class T, class F>
auto observe_node(Element element, Key key, state::Value<T> source,
                  [[clang::annotate("vui.compose.deferred.v2")]] F apply, EffectKeys refresh = {}) -> Element {
    return rstd::move(element).behavior(rstd::move(key), compiler::ObserveNode<T, F> { source, rstd::move(refresh), rstd::rc::make_rc<F>(rstd::move(apply)) });
}
} // namespace vui::compose
