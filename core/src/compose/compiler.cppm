export module vui.compose:compiler;
import :runtime;
import :element;
import :types;
import vui;
export import :inputs;
using namespace rstd::prelude;
using namespace rstd::literals;
using vui::compose::detail::make_composition_rc;
using rstd::rc::Rc;

namespace vui::compose::compiler {
auto compose_invocation(CallSite site, rstd::any::TypeId component_type, CompositionContext::Invocation invocation)
    -> Element;
void compose_observer(CallSite site, rstd::any::TypeId component_type, Rc<ComponentParameters> parameters,
                      Rc<ViewFunction> view);
}

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
inline auto context(rstd::source_location source = rstd::source_location::current()) -> CompositionContext * {
    auto *scope = current();
    require(scope != nullptr, "compose hook requires active evaluation"_str, source);
    return scope;
}
inline auto context(CallSite site) -> CompositionContext * {
    require(site.id != 0, "compose hook requires compiler site"_str, site.source);
    return context(site.source);
}
template <auto Function>
struct FunctionTag {
    static constexpr bool comparable = true;
};
template <class Callable>
struct CallableTag {
    static constexpr bool comparable = __is_empty(Callable);
};
template <class T>
struct TypeIdentity {
    using type = T;
};
template <class P>
using ParameterValue = rstd::mtp::rm_cvf<P>;
template <class P>
using StoredParameter = typename InputTraits<P>::Stored;
template <class P>
using ReplayedParameter = decltype(InputTraits<P>::replay(rstd::mtp::declval<const StoredParameter<P> &>()));
template <class P>
auto replay_parameter(const StoredParameter<P> &value) -> decltype(auto) {
    if constexpr (rstd::mtp::is_ref_lv<P>)
        return InputTraits<P>::replay(value);
    else
        return compiler::retain<ParameterValue<P>>(InputTraits<P>::replay(value));
}
template <class R>
inline constexpr bool restartable = rstd::mtp::same_as<rstd::mtp::rm_cv<R>, Element> ||
                                    rstd::mtp::same_as<rstd::mtp::rm_cv<R>, void>;
template <bool Restartable, class R, class... P>
struct FunctionSignature {
    using Result = R;
};
template <class R, class... P>
struct FunctionSignature<true, R, P...> {
    using Result = R;
    static constexpr bool observer = rstd::mtp::same_as<rstd::mtp::rm_cv<R>, void>;
    using Parameters = rstd::tuple<StoredParameter<P>...>;
    static constexpr bool replayable =
        ((!rstd::mtp::is_ref_rv<P> &&
          (rstd::mtp::is_ref_lv<P> ? rstd::mtp::is_const<rstd::mtp::rm_ref<P>>
                                   : rstd::mtp::init<P, ReplayedParameter<P>> ||
                                         rstd::Impled<ParameterValue<P>, rstd::clone::Clone>)) &&
         ...);
    static constexpr bool comparable = (ParameterEquality<StoredParameter<P>>::comparable && ...);

    template <class... A>
    static auto capture(A &&...args) -> Parameters {
        return Parameters(InputTraits<P>::capture(rstd::forward<A>(args))...);
    }
    template <class F, rstd::size_t... I>
    static auto evaluate(F &callable, const Parameters &parameters, rstd::mtp::index_sequence<I...>) -> R {
        return callable(replay_parameter<P>(parameters.template get<I>())...);
    }
    template <class F>
    static auto evaluate(F &callable, const Parameters &parameters) -> R {
        return evaluate(callable, parameters, rstd::mtp::make_index_sequence<sizeof...(P)> {});
    }
    template <rstd::size_t... I>
    static auto equal(const Parameters &a, const Parameters &b, rstd::mtp::index_sequence<I...>) -> bool {
        return (ParameterEquality<StoredParameter<P>>::equal(a.template get<I>(), b.template get<I>()) && ...);
    }
    static auto equal(const Parameters &a, const Parameters &b) -> bool {
        if constexpr (comparable)
            return equal(a, b, rstd::mtp::make_index_sequence<sizeof...(P)> {});
        else
            return false;
    }
};
template <class T>
struct Signature;
template <class R, class... P>
struct Signature<R (*)(P...)> : FunctionSignature<restartable<R>, R, P...> {};
template <class R, class... P>
struct Signature<R (*)(P...) noexcept> : Signature<R (*)(P...)> {};
template <class R, class C, class... P>
struct Signature<R (C::*)(P...)> : Signature<R (*)(P...)> {};
template <class R, class C, class... P>
struct Signature<R (C::*)(P...) const> : Signature<R (*)(P...)> {};
template <class R, class C, class... P>
struct Signature<R (C::*)(P...) noexcept> : Signature<R (*)(P...)> {};
template <class R, class C, class... P>
struct Signature<R (C::*)(P...) const noexcept> : Signature<R (*)(P...)> {};

template <class F, class... A>
struct CallableSignature
    : Signature<decltype(rstd::mtp::declval<F &>()(rstd::mtp::declval<A>()...)) (*)(rstd::mtp::decay<A>...)> {};
template <class F, class... A>
    requires requires { &F::operator(); }
struct CallableSignature<F, A...> : Signature<decltype(&F::operator())> {};
template <class R, class... P, class... A>
struct CallableSignature<R (*)(P...), A...> : Signature<R (*)(P...)> {};

template <class Tag, class Signature>
struct Arguments final : ComponentParameters {
    typename Signature::Parameters values;
    explicit Arguments(typename Signature::Parameters snapshot) : values(rstd::move(snapshot)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<Arguments>(); }
    auto comparable() const -> bool override { return Tag::comparable && Signature::comparable; }
    auto equal(const ComponentParameters &other) const -> bool override {
        return comparable() && other.type() == type() &&
               Signature::equal(values, static_cast<const Arguments &>(other).values);
    }
};
[[clang::annotate("vui.compose.source.v2")]]
consteval auto source(Serial id, const char *file, const char *function, unsigned line, unsigned column) -> CallSite {
    return { id, rstd::source_location::current(file, function, line, column) };
}
#if LITO_FEAT_COMPOSE_STATISTICS
[[clang::annotate("vui.compose.named-source.v1")]]
consteval auto named_source(Serial id, const char *file, const char *function, unsigned line, unsigned column,
                            const char *diagnostic_name) -> CallSite {
    auto site = source(id, file, function, line, column);
    site.diagnostic_name = diagnostic_name;
    return site;
}
#endif
inline auto identity(CallSite site) -> CallIdentity {
    auto *context = current();
    auto value = context ? context->identity(site.id) : CallIdentity { site.id, 0 };
#if LITO_FEAT_COMPOSE_STATISTICS
    value.diagnostic_name = site.diagnostic_name;
#endif
    return value;
}
template <class Tag, class Signature, class F>
struct Invocation {
    using Storage = Arguments<Tag, Signature>;
    F function;
    typename Signature::Parameters values;
    Rc<ComponentParameters> retained;

    static auto retain(void *address) -> Rc<ComponentParameters> {
        auto &call = *static_cast<Invocation *>(address);
        if (!call.retained)
            call.retained = rstd::rc::make_rc_as_in<ComponentParameters, Storage>(
                vui::compose::detail::composition_allocator(),
                rstd::move(call.values));
        return call.retained.clone();
    }
    static auto evaluate(void *address) -> Element {
        auto &call = *static_cast<Invocation *>(address);
        const auto &parameters = call.retained
                                     ? static_cast<const Storage &>(*call.retained.get()).values
                                     : call.values;
        return Signature::evaluate(call.function, parameters);
    }
    static auto restart(void *address, Rc<ComponentParameters> parameters) -> Rc<ViewFunction> {
        auto &call = *static_cast<Invocation *>(address);
        auto callback = [function = rstd::move(call.function),
                         parameters = rstd::move(parameters)](CompositionContext &) mutable -> typename Signature::Result {
            const auto &values = static_cast<const Storage &>(*parameters.get()).values;
            return Signature::evaluate(function, values);
        };
        if constexpr (Signature::observer)
            return make_composition_rc<ViewFunction>(ViewFunction::Observer {}, rstd::move(callback));
        else
            return make_composition_rc<ViewFunction>(rstd::move(callback));
    }
    auto compose(CallSite site) -> typename Signature::Result {
        auto type = rstd::any::TypeId::of<Tag>();
        if constexpr (Signature::observer) {
            auto parameters = retain(this);
            auto view = restart(this, parameters.clone());
            compose_observer(site, type, rstd::move(parameters), rstd::move(view));
        } else {
            return compose_invocation(site, type,
                                      { this, evaluate, retain, restart, Tag::comparable && Signature::comparable });
        }
    }
};

template <class Tag, class Sig, class F, class... A>
auto dispatch(CallSite site, F &&function, A &&...args) -> typename Sig::Result {
    if constexpr (restartable<typename Sig::Result>) {
        static_assert(Sig::replayable, "compose parameters must support replay");
        return Invocation<Tag, Sig, rstd::mtp::decay<F>> {
            rstd::forward<F>(function), Sig::capture(rstd::forward<A>(args)...), {}
        }.compose(site);
    } else {
        auto guard = context(site)->value_group(site.id);
        try {
            return rstd::forward<F>(function)(rstd::forward<A>(args)...);
        } catch (ComposeError &error) {
            if (!error.source.line())
                error.source = site.source;
            throw;
        }
    }
}

template <auto Function, class... A>
[[clang::annotate("vui.compose.call.v5")]]
auto call(CallSite site, typename TypeIdentity<A>::type... args)
    -> typename Signature<decltype(Function)>::Result {
    return dispatch<FunctionTag<Function>, Signature<decltype(Function)>>(site, Function, rstd::forward<A>(args)...);
}

template <class F, class... A>
[[clang::annotate("vui.compose.invoke.v4")]]
auto invoke(CallSite site, F &&callable, A &&...args) -> typename CallableSignature<rstd::mtp::decay<F>, A...>::Result {
    using Callable = rstd::mtp::decay<F>;
    return dispatch<CallableTag<Callable>, CallableSignature<Callable, A...>>(
        site, rstd::forward<F>(callable), rstd::forward<A>(args)...);
}
}
}
