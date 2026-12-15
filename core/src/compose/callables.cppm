export module vui.compose:callables;
import :compiler;
import :runtime;
import :element;
import :environment;
import :types;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::rc::Rc;

export namespace vui::compose {
template <class Signature>
class Action;
template <class... A>
class ContentFor;

template <class F, class... A>
concept EventCallback = requires(F &callback, A &&...args) {
    requires rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), void> ||
                 rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), ComposeResult<empty>>;
};

namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T>
inline constexpr bool ordinary_content = false;
template <class... A>
inline constexpr bool ordinary_content<ContentFor<A...>> = true;
template <class T>
inline constexpr bool action_handle = false;
template <class Signature>
inline constexpr bool action_handle<Action<Signature>> = true;

template <class F, class R, class... A>
concept ActionBody = !ordinary_content<rstd::mtp::decay<F>> &&
                     ((rstd::mtp::same_as<R, ComposeResult<empty>> && EventCallback<F, A...>) ||
                      (!rstd::mtp::same_as<R, ComposeResult<empty>> && requires(F &callback, A &&...args) {
                          { callback(rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<R>;
                          requires !rstd::mtp::same_as<R, void> ||
                                       rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), void>;
                      }));

template <class F, class... A>
concept ContentBody = !action_handle<rstd::mtp::decay<F>> &&
                      !ordinary_content<rstd::mtp::decay<F>> &&
                      (requires(F &body, A &&...args) {
        { body(rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>; } || requires(F &body, CompositionContext &context, A &&...args) {
        { body(context, rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>; });

template <class F, class... A>
concept SlotBody = ContentBody<F, A...> || (sizeof...(A) != 0 && ContentBody<F>);

template <class F, class... A>
auto evaluate_content(F &body, CompositionContext &context, A &&...args) -> Element {
    if constexpr (requires { { body(rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>; })
        return body(rstd::forward<A>(args)...);
    else if constexpr (requires { { body(context, rstd::forward<A>(args)...) } -> rstd::mtp::convertible_to<Element>; })
        return body(context, rstd::forward<A>(args)...);
    else if constexpr (requires { { body() } -> rstd::mtp::convertible_to<Element>; })
        return body();
    else
        return body(context);
}

template <class Function, class F>
struct CallbackModel final : Function {
    F callback;
    explicit CallbackModel(F &&value) : Function { Function::template call<F> }, callback(rstd::move(value)) {}
};
template <class Function, class F>
auto make_callback(F &&callback) -> Rc<Function> {
    return rstd::rc::make_rc_as_in<Function, CallbackModel<Function, F>>(
        detail::composition_allocator(),
        rstd::move(callback));
}

template <class... A>
struct ContentTag {};
template <class... A>
struct ContentFunction {
    Element (*dispatch)(ContentFunction &, CompositionContext &, A &&...);

    template <class F>
    static auto call(ContentFunction &self, CompositionContext &context, A &&...args) -> Element {
        auto &body = static_cast<CallbackModel<ContentFunction, F> &>(self).callback;
        return evaluate_content(body, context, rstd::forward<A>(args)...);
    }
    auto invoke(CompositionContext &context, A &&...args) -> Element {
        return dispatch(*this, context, rstd::forward<A>(args)...);
    }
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
            return function.get()->invoke(context, rstd::forward<A>(args)...);
        };
        return Signature::evaluate(call, arguments);
    }
};
template <class Signature>
struct ActionFunction;
template <class R, class... A>
struct ActionFunction<R(A...)> {
    R (*dispatch)(ActionFunction &, A &&...);

    template <class F>
    static auto call(ActionFunction &self, A &&...args) -> R {
        auto &callback = static_cast<CallbackModel<ActionFunction, F> &>(self).callback;
        if constexpr (rstd::mtp::same_as<R, ComposeResult<empty>> &&
                      rstd::mtp::same_as<decltype(callback(rstd::forward<A>(args)...)), void>) {
            callback(rstd::forward<A>(args)...);
            return Ok(empty {});
        } else {
            return callback(rstd::forward<A>(args)...);
        }
    }
    auto invoke(A &&...args) -> R { return dispatch(*this, rstd::forward<A>(args)...); }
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
        requires compiler::SlotBody<F, A...>
    ContentFor([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body)
        : function_(compiler::make_callback<compiler::ContentFunction<A...>>(rstd::move(body))) {}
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
    auto operator==(const ContentFor &other) const -> bool { return same_instance(other); }
};
using Content = ContentFor<>;

namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class F, class... A>
concept RemountBody = ContentBody<F, A...>;
}

template <class... A>
class [[clang::annotate("vui.compose.content.type.v2"), clang::annotate("vui.compose.remount.type.v1")]] RemountContentFor {
    Rc<compiler::ContentFunction<A...>> function_;
    friend class LazyContent;

    explicit RemountContentFor(Rc<compiler::ContentFunction<A...>> function) : function_(rstd::move(function)) {}

    template <class F>
    static auto from_checked(F body) -> RemountContentFor {
        return RemountContentFor(compiler::make_callback<compiler::ContentFunction<A...>>(rstd::move(body)));
    }

    auto evaluate(CompositionContext &context, A... args) const -> Element {
        auto function = function_;
        return function.get()->invoke(context, rstd::forward<A>(args)...);
    }

  public:
    // A lazy slot may evaluate the factory again after its previous subtree retires.
    template <class F>
        requires compiler::RemountBody<F, A...>
    RemountContentFor(
        [[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2"),
          clang::annotate("vui.compose.remount.v1")]] F body)
        : function_(compiler::make_callback<compiler::ContentFunction<A...>>(rstd::move(body))) {}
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
template <class R, class... A>
class [[clang::annotate("vui.compose.action.v2")]] Action<R(A...)> {
    Rc<compiler::ActionFunction<R(A...)>> function_;

  public:
    using Signature = R(A...);
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, Action> &&
                 compiler::ActionBody<F, R, A...>)
    Action([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback)
        : function_(compiler::make_callback<compiler::ActionFunction<R(A...)>>(rstd::move(callback))) {}
    Action(const Action &) = default;
    Action(Action &&) = default;
    auto operator=(const Action &) -> Action & = default;
    auto operator=(Action &&) -> Action & = default;
    auto operator()(A... args) const -> R {
        auto function = function_;
        return function.get()->invoke(rstd::forward<A>(args)...);
    }
    auto same_instance(const Action &other) const -> bool { return function_.get() == other.function_.get(); }
    auto operator==(const Action &other) const -> bool { return same_instance(other); }
};

namespace compiler {
template <class Signature, class F>
struct ActionTarget {
    using Type = Action<Signature>;
};
template <class F>
struct ActionTarget<void, F> {
    using Type = Action<typename CallableSignature<F>::Function>;
};
template <class Signature, class F>
using TargetAction = typename ActionTarget<Signature, F>::Type;

template <class F>
struct ConditionalAction {
    bool enabled;
    F callback;
};

template <class Handle>
class OptionalCallback {
  protected:
    Option<Handle> value_;
    OptionalCallback() = default;
    explicit OptionalCallback(Handle value) : value_(Some(rstd::move(value))) {}
    explicit OptionalCallback(Option<Handle> value) : value_(rstd::move(value)) {}
    OptionalCallback(const OptionalCallback &other) : value_(other.copy()) {}
    OptionalCallback(OptionalCallback &&) = default;
    auto operator=(const OptionalCallback &other) -> OptionalCallback & {
        value_ = other.copy();
        return *this;
    }
    auto operator=(OptionalCallback &&) -> OptionalCallback & = default;
    auto copy() const -> Option<Handle> { return value_ ? Some(Handle(*value_)) : None<Handle>(); }

  public:
    auto is_some() const -> bool { return value_.is_some(); }
    auto is_none() const -> bool { return value_.is_none(); }
    auto into_option() && -> Option<Handle> { return value_.take(); }
    explicit operator bool() const { return is_some(); }
    auto operator*() const & -> const Handle & { return *value_; }
    auto operator->() const & -> const Handle * { return &*value_; }
    auto operator==(const OptionalCallback &other) const -> bool { return same_instance(other); }
    auto same_instance(const OptionalCallback &other) const -> bool {
        return is_some() == other.is_some() && (!value_ || value_->same_instance(*other));
    }
};
}

template <class F>
auto action_if(bool enabled,
               [[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback)
    -> compiler::ConditionalAction<F> {
    return { enabled, rstd::move(callback) };
}

template <class Signature>
class OptionalAction;
template <class R, class... A>
class OptionalAction<R(A...)> : public compiler::OptionalCallback<Action<R(A...)>> {
    using Handle = Action<R(A...)>;
    using Base = compiler::OptionalCallback<Handle>;

  public:
    OptionalAction() = default;
    OptionalAction(Handle action) : Base(rstd::move(action)) {}
    OptionalAction(Option<Handle> action) : Base(rstd::move(action)) {}
    template <class F>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<F>, Handle> && compiler::ActionBody<F, R, A...>)
    OptionalAction([[clang::annotate("vui.compose.event.v1"), clang::annotate("vui.compose.deferred.v2")]] F callback)
        : Base(Handle(rstd::move(callback))) {}
    template <class F>
        requires rstd::mtp::init<Handle, F>
    OptionalAction(compiler::ConditionalAction<F> action) {
        if (action.enabled)
            this->value_ = Some(Handle(rstd::move(action.callback)));
    }
};

template <class... A>
class [[clang::annotate("vui.compose.content.type.v2")]] OptionalContentFor
    : public compiler::OptionalCallback<ContentFor<A...>> {
    using Handle = ContentFor<A...>;
    using Base = compiler::OptionalCallback<Handle>;

  public:
    OptionalContentFor() = default;
    OptionalContentFor(Handle content) : Base(rstd::move(content)) {}
    OptionalContentFor(Option<Handle> content) : Base(rstd::move(content)) {}
    template <class F>
        requires compiler::SlotBody<F, A...>
    OptionalContentFor([[clang::annotate("vui.compose.content.v2"), clang::annotate("vui.compose.deferred.v2")]] F body)
        : Base(Handle(rstd::move(body))) {}
};
using OptionalContent = OptionalContentFor<>;

template <class... A>
struct ParameterEquality<OptionalContentFor<A...>> : compiler::InstanceEquality<OptionalContentFor<A...>> {};
template <class S>
struct ParameterEquality<OptionalAction<S>> : compiler::InstanceEquality<OptionalAction<S>> {};
template <class... A>
struct ParameterEquality<ContentFor<A...>> : compiler::InstanceEquality<ContentFor<A...>> {};
template <class S>
struct ParameterEquality<Action<S>> : compiler::InstanceEquality<Action<S>> {};
}
