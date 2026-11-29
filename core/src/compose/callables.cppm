export module vui.compose:callables;
import :compiler;
import :runtime;
import :element;
import :environment;
import :types;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::compose {
namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class... A> struct ContentTag {};
template <class... A> struct ContentFunction {
    Box<rstd::dyn<rstd::FnMut<ComposeResult<Element>(CompositionContext &, A...)>>> invoke;
    template <class F>
    explicit ContentFunction(F body)
        : invoke(Box<rstd::dyn<rstd::FnMut<ComposeResult<Element>(CompositionContext &, A...)>>>::make(
              [body = rstd::move(body)](CompositionContext &context, A... args) mutable -> ComposeResult<Element> {
                  if constexpr (requires { body(context, rstd::forward<A>(args)...); })
                      return evaluated(body(context, rstd::forward<A>(args)...));
                  else
                      return evaluated(body(rstd::forward<A>(args)...));
              })) {}
};
template <class... A> struct ContentParameters final : ComponentParameters {
    using Signature = compiler::Signature<ComposeResult<Element> (*)(A...)>;
    rstd::rc::Rc<ContentFunction<A...>> function;
    typename Signature::Parameters arguments;

    explicit ContentParameters(rstd::rc::Rc<ContentFunction<A...>> value, A... args)
        : function(rstd::move(value)), arguments(Signature::capture(rstd::forward<A>(args)...)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<ContentParameters>(); }
    auto equal(const ComponentParameters &other) const -> bool override {
        if (other.type() != type()) return false;
        const auto &parameters = static_cast<const ContentParameters &>(other);
        return function.get() == parameters.function.get() && Signature::equal(arguments, parameters.arguments);
    }
    auto evaluate(CompositionContext &context) -> ComposeResult<Element> {
        auto call = [&](A... args) { return (*function.get()->invoke)(context, rstd::forward<A>(args)...); };
        return Signature::evaluate(call, arguments);
    }
};
template <class Signature> struct ActionFunction {
    Box<rstd::dyn<rstd::FnMut<Signature>>> invoke;
    template <class F>
    explicit ActionFunction(F callback) : invoke(Box<rstd::dyn<rstd::FnMut<Signature>>>::make(rstd::move(callback))) {}
};
}

template <class... A> class [[clang::annotate("vui.compose.content.type.v2")]] ContentFor {
    using Parameters = compiler::ContentParameters<A...>;
    rstd::rc::Rc<compiler::ContentFunction<A...>> function_;
    friend class LazyContent;

    auto evaluate(CompositionContext &context, A... args) const -> ComposeResult<Element> {
        auto function = function_;
        return (*function.get()->invoke)(context, rstd::forward<A>(args)...);
    }

    template <class Identity>
    auto describe(Identity identity, source_location source, A... args) const -> Element {
        auto parameters = rstd::rc::Rc<ComponentParameters>(new Parameters(function_, rstd::forward<A>(args)...));
        auto evaluate = [parameters](CompositionContext &context) mutable {
            return static_cast<Parameters &>(*parameters.get()).evaluate(context);
        };
        return component<compiler::ContentTag<A...>>(rstd::move(identity), rstd::move(evaluate), source,
                                                     rstd::move(parameters));
    }

  public:
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, ContentFor>)
    explicit ContentFor([[clang::annotate("vui.compose.content.v2")]] F body)
        : function_(rstd::rc::make_rc<compiler::ContentFunction<A...>>(rstd::move(body))) {}
    ContentFor(const ContentFor &) = default;
    ContentFor(ContentFor &&) = default;
    auto operator=(const ContentFor &) -> ContentFor & = default;
    auto operator=(ContentFor &&) -> ContentFor & = default;

    auto compose(Key key, A... args, source_location source = source_location::current()) const -> Element {
        return describe(rstd::move(key), source, rstd::forward<A>(args)...);
    }

    [[clang::annotate("vui.compose.content.call.v2")]]
    auto operator()(A... args, CallSite site = {}) const -> ComposeResult<Element> {
        if (!site.id) {
            auto error = ComposeError(ComposeStage::Evaluation);
            error.source = site.source;
            error.operation = String::make("Content invocation requires a compose compiler site"_str);
            return Err(rstd::move(error));
        }
        return Ok(describe(compiler::identity(site), site.source, rstd::forward<A>(args)...));
    }
    auto same_instance(const ContentFor &other) const -> bool { return function_.get() == other.function_.get(); }
};
using Content = ContentFor<>;
inline auto provide(Vec<LocalBinding> values, Content content,
                    source_location source = source_location::current()) -> Element {
    return provide(rstd::move(values), content.compose(Key{"provided-content"_str}, source), source);
}
inline auto provide(initializer_list<LocalBinding> values, Content content,
                    source_location source = source_location::current()) -> Element {
    return provide(values, content.compose(Key{"provided-content"_str}, source), source);
}
template <class F> auto make_content([[clang::annotate("vui.compose.content.v2")]] F body) -> Content {
    return Content(rstd::move(body));
}

template <class Signature> class Action;
template <class R, class... A> class [[clang::annotate("vui.compose.action.v2")]] Action<R(A...)> {
    rstd::rc::Rc<compiler::ActionFunction<R(A...)>> function_;

  public:
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, Action>)
    explicit Action(F callback)
        : function_(rstd::rc::make_rc<compiler::ActionFunction<R(A...)>>(rstd::move(callback))) {}
    Action(const Action &) = default;
    Action(Action &&) = default;
    auto operator=(const Action &) -> Action & = default;
    auto operator=(Action &&) -> Action & = default;
    auto operator()(A... args) const -> R {
        auto function = function_;
        return function.get()->invoke->operator()(rstd::forward<A>(args)...);
    }
    auto same_instance(const Action &other) const -> bool { return function_.get() == other.function_.get(); }
};
template <class... A> struct InputTraits<ContentFor<A...>> {
    using Stored = ContentFor<A...>;
    static constexpr bool comparable = true;
    static auto capture(Stored value) -> Stored { return value; }
    static auto replay(const Stored &value) -> const Stored & { return value; }
    static auto equal(const Stored &a, const Stored &b) -> bool { return a.same_instance(b); }
};
template <class S> struct InputTraits<Action<S>> {
    using Stored = Action<S>;
    static constexpr bool comparable = true;
    static auto capture(Action<S> value) -> Stored { return value; }
    static auto replay(const Stored &value) -> const Action<S> & { return value; }
    static auto equal(const Stored &a, const Stored &b) -> bool { return a.same_instance(b); }
};
}
