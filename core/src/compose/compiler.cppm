export module vui.compose:compiler;
import :runtime;
import :element;
import :types;
export import :inputs;
using namespace rstd::prelude;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <auto Function> struct FunctionTag {};
template <class Callable> struct CallableTag {};
template <class T> struct TypeIdentity { using type = T; };
template <class T> struct Signature;
template <class R, class... P> struct Signature<R (*)(P...)> {
    using Result = R;
    using Parameters = rstd::tuple<typename InputTraits<P>::Stored...>;
    static constexpr bool replayable =
        ((!rstd::mtp::is_ref_rv<P> && (!rstd::mtp::is_ref_lv<P> || rstd::mtp::is_const<rstd::mtp::rm_ref<P>>) &&
          rstd::mtp::init<P, decltype(InputTraits<P>::replay(
                                 rstd::mtp::declval<const typename InputTraits<P>::Stored &>()))>) &&
         ...);
    static constexpr bool comparable = (InputTraits<P>::comparable && ...);
    template <class... A> static auto capture(A &&...args) -> Parameters {
        static_assert(sizeof...(P) == sizeof...(A), "compose arguments must match the selected function signature");
        return Parameters(InputTraits<P>::capture(rstd::forward<A>(args))...);
    }
    template <class F, rstd::size_t... I>
    static auto evaluate(F &callable, const Parameters &parameters, rstd::mtp::index_sequence<I...>) -> R {
        return callable(InputTraits<P>::replay(parameters.template get<I>())...);
    }
    template <class F> static auto evaluate(F &callable, const Parameters &parameters) -> R {
        return evaluate(callable, parameters, rstd::mtp::make_index_sequence<sizeof...(P)>{});
    }
    template <rstd::size_t... I>
    static auto equal(const Parameters &a, const Parameters &b, rstd::mtp::index_sequence<I...>) -> bool {
        return (InputTraits<P>::equal(a.template get<I>(), b.template get<I>()) && ...);
    }
    static auto equal(const Parameters &a, const Parameters &b) -> bool {
        if constexpr (comparable)
            return equal(a, b, rstd::mtp::make_index_sequence<sizeof...(P)>{});
        else
            return false;
    }
};
template <class R, class... P> struct Signature<R (*)(P...) noexcept> : Signature<R (*)(P...)> {};
template <class R, class C, class... P> struct Signature<R (C::*)(P...)> : Signature<R (*)(P...)> {};
template <class R, class C, class... P> struct Signature<R (C::*)(P...) const> : Signature<R (*)(P...)> {};
template <class R, class C, class... P> struct Signature<R (C::*)(P...) noexcept> : Signature<R (*)(P...)> {};
template <class R, class C, class... P> struct Signature<R (C::*)(P...) const noexcept> : Signature<R (*)(P...)> {};

template <class F, class... A>
struct CallableSignature
    : Signature<decltype(rstd::mtp::declval<F &>()(rstd::mtp::declval<A>()...)) (*)(rstd::mtp::decay<A>...)> {};
template <class F, class... A>
    requires requires { &F::operator(); }
struct CallableSignature<F, A...> : Signature<decltype(&F::operator())> {};
template <class R, class... P, class... A> struct CallableSignature<R (*)(P...), A...> : Signature<R (*)(P...)> {};

template <class Tag, class Signature> struct Arguments final : ComponentParameters {
    typename Signature::Parameters values;
    explicit Arguments(typename Signature::Parameters snapshot) : values(rstd::move(snapshot)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<Arguments>(); }
    auto equal(const ComponentParameters &other) const -> bool override {
        return other.type() == type() && Signature::equal(values, static_cast<const Arguments &>(other).values);
    }
};
template <class R> auto evaluated(R result) -> ComposeResult<Element> {
    if constexpr (rstd::mtp::same_as<R, Element>)
        return Ok(rstd::move(result));
    else
        return result;
}
template <class R> auto described(Element value) -> R {
    static_assert(rstd::mtp::same_as<R, Element> || rstd::mtp::same_as<R, ComposeResult<Element>>,
                  "compose functions must return Element or ComposeResult<Element>");
    if constexpr (rstd::mtp::same_as<R, Element>)
        return value;
    else
        return Ok(rstd::move(value));
}
[[clang::annotate("vui.compose.source.v2")]]
consteval auto source(Serial id, const char *file, const char *function, unsigned line, unsigned column) -> CallSite {
    return {id, rstd::source_location::current(file, function, line, column)};
}
inline auto identity(CallSite site) -> CallIdentity {
    return current() ? current()->identity(site.id) : CallIdentity{site.id, 0};
}
template <class Tag, class Signature, class F> struct Invocation {
    using Storage = Arguments<Tag, Signature>;
    F function;
    typename Signature::Parameters values;
    rstd::rc::Rc<ComponentParameters> retained;

    static auto retain(void *address) -> rstd::rc::Rc<ComponentParameters> {
        auto &call = *static_cast<Invocation *>(address);
        if (!call.retained)
            call.retained = rstd::rc::Rc<ComponentParameters>(new Storage(rstd::move(call.values)));
        return call.retained.clone();
    }
    static auto evaluate(void *address) -> ComposeResult<Element> {
        auto &call = *static_cast<Invocation *>(address);
        const auto &parameters = call.retained
            ? static_cast<const Storage &>(*call.retained.get()).values : call.values;
        return evaluated(Signature::evaluate(call.function, parameters));
    }
    static auto restart(void *address, rstd::rc::Rc<ComponentParameters> parameters) -> rstd::rc::Rc<ViewFunction> {
        auto &call = *static_cast<Invocation *>(address);
        return rstd::rc::make_rc<ViewFunction>([function = rstd::move(call.function), parameters = rstd::move(parameters)]
            (CompositionContext &) mutable -> ComposeResult<Element> {
                const auto &values = static_cast<const Storage &>(*parameters.get()).values;
                return evaluated(Signature::evaluate(function, values));
            });
    }
    auto compose(CallSite site) -> typename Signature::Result {
        using R = typename Signature::Result;
        auto *context = current();
        if (site.id && context && context->synchronous()) {
            auto result = context->invoke(context->identity(site.id), rstd::any::TypeId::of<Tag>(), site.source,
                {this, evaluate, retain, restart, Signature::comparable});
            if constexpr (rstd::mtp::same_as<R, ComposeResult<Element>>)
                return result;
            else {
                if (result.is_ok())
                    return result.unwrap();
                context->fail(result.unwrap_err());
            }
        } else if (site.id) {
            auto data = rstd::rc::make_rc<ElementData>();
            data.get()->kind = ElementKind::Component;
            data.get()->identity = Some(identity(site));
            data.get()->component_type = rstd::any::TypeId::of<Tag>();
            data.get()->source = site.source;
            data.get()->parameters = retain(this);
            data.get()->view = restart(this, data->parameters.clone());
            return described<R>(Element(rstd::move(data)));
        }
        auto data = rstd::rc::make_rc<ElementData>();
        data.get()->source = site.source;
        data.get()->invalid = true;
        return described<R>(Element(rstd::move(data)));
    }
};

template <auto Function, class... A>
[[clang::annotate("vui.compose.call.v4")]]
auto call(CallSite site, typename TypeIdentity<A>::type... args)
    -> typename Signature<decltype(Function)>::Result {
    using FunctionSignature = Signature<decltype(Function)>;
    static_assert(FunctionSignature::replayable, "compose function parameters must support replay");
    return Invocation<FunctionTag<Function>, FunctionSignature, decltype(Function)>{
        Function, FunctionSignature::capture(rstd::forward<A>(args)...), {}}.compose(site);
}

template <class F, class... A>
[[clang::annotate("vui.compose.invoke.v3")]]
auto invoke(CallSite site, F callable, A &&...args) -> typename CallableSignature<F, A...>::Result {
    using FunctionSignature = CallableSignature<F, A...>;
    static_assert(FunctionSignature::replayable, "compose callable parameters must support replay");
    return Invocation<CallableTag<F>, FunctionSignature, F>{
        rstd::move(callable), FunctionSignature::capture(rstd::forward<A>(args)...), {}}.compose(site);
}
}
}
