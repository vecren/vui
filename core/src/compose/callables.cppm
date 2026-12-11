export module vui.compose:callables;
import :compiler;
import :runtime;
import :element;
import :environment;
import :types;
import vui;
using namespace rstd::prelude;
using vui::compose::detail::make_composition_rc;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui::compose {
template <class F, class... A>
concept EventCallback = requires(F &callback, A &&...args) {
    requires rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), void> ||
                 rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), ComposeResult<empty>>;
};

namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class F, class... A>
concept ContentBody = requires(F &body, A &&...args) {
    { body(rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>;
} || requires(F &body, CompositionContext &context, A &&...args) {
    { body(context, rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>;
};

template <class F, class... A>
auto evaluate_content(F &body, CompositionContext &context, A &&...args) -> Element {
    if constexpr (requires { body(context, rstd::forward<A>(args)...); })
        return body(context, rstd::forward<A>(args)...);
    else
        return body(rstd::forward<A>(args)...);
}

template <class... A>
struct ContentTag {};
template <class... A>
struct ContentFunction {
    Box<rstd::dyn<rstd::FnMut<Element(CompositionContext &, A...)>>> invoke;
    template <class F>
    explicit ContentFunction(F body)
        : invoke(Box<rstd::dyn<rstd::FnMut<Element(CompositionContext &, A...)>>>::make(
              [body = rstd::move(body)](CompositionContext &context, A... args) mutable -> Element {
                  return evaluate_content(body, context, rstd::forward<A>(args)...);
              })) {}
};
template <class... A>
struct ContentParameters final : ComponentParameters {
    using Signature = compiler::Signature<Element (*)(A...)>;
    Rc<ContentFunction<A...>> function;
    typename Signature::Parameters arguments;

    explicit ContentParameters(Rc<ContentFunction<A...>> value, A... args)
        : function(rstd::move(value)), arguments(Signature::capture(rstd::forward<A>(args)...)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<ContentParameters>(); }
    auto comparable() const -> bool override { return Signature::comparable; }
    auto equal(const ComponentParameters &other) const -> bool override {
        if (other.type() != type())
            return false;
        const auto &parameters = static_cast<const ContentParameters &>(other);
        return function.get() == parameters.function.get() && Signature::equal(arguments, parameters.arguments);
    }
    auto evaluate(CompositionContext &context) -> Element {
        auto call = [&](A... args) {
            return (*function.get()->invoke)(context, rstd::forward<A>(args)...);
        };
        return Signature::evaluate(call, arguments);
    }
};
template <class Signature>
struct ActionFunction;
template <class R, class... A>
struct ActionFunction<R(A...)> {
    using Function = Box<rstd::dyn<rstd::FnMut<R(A...)>>>;
    Function invoke;

    template <class F>
    static auto erase(F callback) -> Function {
        if constexpr (rstd::mtp::same_as<R, ComposeResult<empty>> &&
                      rstd::mtp::same_as<decltype(callback(rstd::mtp::declval<A>()...)), void>) {
            return Function::make([callback = rstd::move(callback)](A... args) mutable -> ComposeResult<empty> {
                callback(rstd::forward<A>(args)...);
                return Ok(empty {});
            });
        } else {
            return Function::make(rstd::move(callback));
        }
    }

    template <class F>
    explicit ActionFunction(F callback) : invoke(erase(rstd::move(callback))) {}
};
}

template <class... A>
class [[clang::annotate("vui.compose.content.type.v2")]] ContentFor {
    using Parameters = compiler::ContentParameters<A...>;
    Rc<compiler::ContentFunction<A...>> function_;

    template <class Identity>
    auto describe(Identity identity, source_location source, A... args) const -> Element {
        auto parameters = rstd::rc::make_rc_as_in<ComponentParameters, Parameters>(
            detail::composition_allocator(),
            function_,
            rstd::forward<A>(args)...);
        auto evaluate = [parameters](CompositionContext &context) mutable {
            return static_cast<Parameters &>(*parameters.get()).evaluate(context);
        };
        return component<compiler::ContentTag<A...>>(rstd::move(identity), rstd::move(evaluate), source, rstd::move(parameters));
    }

  public:
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, ContentFor>)
    explicit ContentFor([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body)
        : function_(make_composition_rc<compiler::ContentFunction<A...>>(rstd::move(body))) {}
    ContentFor(const ContentFor &) = default;
    ContentFor(ContentFor &&) = default;
    auto operator=(const ContentFor &) -> ContentFor & = default;
    auto operator=(ContentFor &&) -> ContentFor & = default;

    auto compose(Key key, A... args, source_location source = source_location::current()) const -> Element {
        return describe(rstd::move(key), source, rstd::forward<A>(args)...);
    }

    [[clang::annotate("vui.compose.content.call.v2")]]
    auto operator()(A... args, CallSite site = {}) const -> Element {
        require(site.id != 0, "Content invocation requires a compose compiler site"_str, site.source);
        return describe(compiler::identity(site), site.source, rstd::forward<A>(args)...);
    }
    auto same_instance(const ContentFor &other) const -> bool { return function_.get() == other.function_.get(); }
};
using Content = ContentFor<>;

namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T>
inline constexpr bool ordinary_content = false;
template <class... A>
inline constexpr bool ordinary_content<ContentFor<A...>> = true;

template <class F, class... A>
concept RemountBody = !ordinary_content<rstd::mtp::decay<F>> && ContentBody<F, A...>;
}

template <class... A>
class [[clang::annotate("vui.compose.content.type.v2"), clang::annotate("vui.compose.remount.type.v1")]] RemountContentFor {
    Rc<compiler::ContentFunction<A...>> function_;
    friend class LazyContent;

    explicit RemountContentFor(Rc<compiler::ContentFunction<A...>> function) : function_(rstd::move(function)) {}

    template <class F>
    static auto from_checked(F body) -> RemountContentFor {
        return RemountContentFor(make_composition_rc<compiler::ContentFunction<A...>>(rstd::move(body)));
    }

    auto evaluate(CompositionContext &context, A... args) const -> Element {
        auto function = function_;
        return (*function.get()->invoke)(context, rstd::forward<A>(args)...);
    }

  public:
    // A lazy slot may evaluate the factory again after its previous subtree retires.
    template <class F>
        requires compiler::RemountBody<F, A...>
    explicit RemountContentFor(
        [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
          clang::annotate("vui.compose.remount.v1")]] F body)
        : function_(make_composition_rc<compiler::ContentFunction<A...>>(rstd::move(body))) {}
};
using RemountContent = RemountContentFor<>;

inline auto provide(Vec<LocalBinding> values, Content content,
                    source_location source = source_location::current()) -> Element {
    return provide(rstd::move(values), content.compose(Key { "provided-content"_str }, source), source);
}
inline auto provide(initializer_list<LocalBinding> values, Content content,
                    source_location source = source_location::current()) -> Element {
    return provide(values, content.compose(Key { "provided-content"_str }, source), source);
}
template <class F>
auto make_content([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body)
    -> Content {
    return Content(rstd::move(body));
}

template <compiler::ContentBody F>
auto provide(Vec<LocalBinding> values,
             [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body,
             source_location source = source_location::current()) -> Element {
    return provide(rstd::move(values), Content(rstd::move(body)), source);
}
template <compiler::ContentBody F>
auto provide(initializer_list<LocalBinding> values,
             [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body,
             source_location source = source_location::current()) -> Element {
    return provide(values, Content(rstd::move(body)), source);
}

template <class Signature>
class Action;
template <class R, class... A>
class [[clang::annotate("vui.compose.action.v2")]] Action<R(A...)> {
    Rc<compiler::ActionFunction<R(A...)>> function_;

  public:
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, Action> &&
                 (!rstd::mtp::same_as<R, ComposeResult<empty>> || EventCallback<F, A...>))
    explicit(!rstd::mtp::same_as<R, ComposeResult<empty>>)
        Action([[clang::annotate("vui.compose.deferred.v2")]] F callback)
        : function_(make_composition_rc<compiler::ActionFunction<R(A...)>>(rstd::move(callback))) {}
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
template <class... A>
struct ParameterEquality<ContentFor<A...>> : compiler::InstanceEquality<ContentFor<A...>> {};
template <class S>
struct ParameterEquality<Action<S>> : compiler::InstanceEquality<Action<S>> {};
}
