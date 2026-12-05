export module vui.compose:state_binding;
import :behavior;
import :element;
import :runtime;
import :types;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T, class F>
struct ObserveNode {
    struct State {
        state::Value<T> source;
        EffectKeys refresh;
        Rc<F> apply;
        Weak<State> receiver;
        Option<StateBinding<T>> binding;
        bool attached {};
    };
    state::Value<T> source;
    EffectKeys refresh;
    Rc<F> apply;

    auto create() const -> State { return { .source = source, .refresh = refresh, .apply = apply }; }

    auto connect(State &state, BehaviorContext &context) const -> ComposeResult<empty> {
        if (!source.id().graph) {
            state.binding = None();
            return Ok(empty {});
        }
        const auto binding_error = [](StateBindingError error) {
            if (error.state)
                return state_error(*error.state);
            return ComposeError(ComposeStage::Effect, error.ui);
        };
        if (state.binding && state.binding->alive()) {
            auto changed = state.binding->replace_source(source);
            if (changed.is_err())
                return Err(binding_error(changed.unwrap_err()));
            return Ok(empty {});
        }

        const auto target = context.target();
        auto mount = context.document().mount_state(target);
        if (mount.is_err())
            return Err(ComposeError(ComposeStage::Effect, Some(mount.unwrap_err())));
        auto bound = context.session().state_bindings().watch(
            source,
            [receiver = state.receiver, target, generation = mount->generation](StateUpdateContext &update,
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
        state.binding = Some(bound.unwrap());
        return Ok(empty {});
    }

    auto update(State &state, BehaviorContext &context) const -> ComposeResult<ModifierChange> {
        if (state.attached && (state.source.id() != source.id() || state.refresh != refresh)) {
            auto connected = connect(state, context);
            if (connected.is_err())
                return Err(connected.unwrap_err());
        }
        state.source = source;
        state.refresh = refresh;
        state.apply = apply;
        return Ok(ModifierChange::None);
    }

    auto attach(State &state, BehaviorContext &context, Weak<State> receiver) const -> ComposeResult<EffectLease> {
        state.receiver = receiver;
        auto connected = connect(state, context);
        if (connected.is_err())
            return Err(connected.unwrap_err());
        state.attached = true;
        return Ok(EffectLease([receiver = rstd::move(receiver)] {
            if (auto state = receiver.upgrade()) {
                state->get()->attached = false;
                state->get()->binding = None();
            }
        }));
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
