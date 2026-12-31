export module vui.js:native;
export import vui.js.inputs;
import vui.compose;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
struct Props;
struct Engine;

// Compose values and callbacks can be copied while their JS references remain live.
class Stored {
    vecjs::Root root;

  public:
    Stored(vecjs::Realm &realm, vecjs::Value value) : root(realm, value) {
        compose::require(root.exit == vecjs::Exit::Return, "foreign JS reference"_str);
    }
    Stored(const Stored &other) {
        if (other.root.owner)
            root = vecjs::Root(*other.root.owner, other.get());
    }
    Stored(Stored &&) noexcept = default;
    auto operator=(const Stored &other) -> Stored & { return *this = Stored(other); }
    auto operator=(Stored &&) noexcept -> Stored & = default;
    auto get() const -> vecjs::Value { return root.get(); }
    auto operator==(const Stored &other) const -> bool { return vecjs::same_value(get(), other.get()); }
};

struct BoundCallback {
    mutable rstd::rc::Rc<Engine> owner;
    Stored function;
    rstd::rc::Weak<compose::ComposeSignal> signal;
    bool callable;

    BoundCallback(const Props &, ref<str>, vecjs::Value, bool content, compose::CompositionContext &scope = *compose::compiler::context());
    BoundCallback(const BoundCallback &);
    auto operator=(const BoundCallback &) -> BoundCallback &;
    auto operator=(BoundCallback &&) noexcept -> BoundCallback &;
    BoundCallback(BoundCallback &&) noexcept;
    ~BoundCallback();
    auto realm() -> vecjs::Realm &;
    auto active() const -> bool;
    auto checked(vecjs::Root result) -> vecjs::Root;
    auto invoke(rstd::initializer_list<vecjs::Value> args) -> compose::ComposeResult<empty>;
    void report(compose::ComposeError error) const;
    auto render(compose::CompositionContext &scope, rstd::initializer_list<vecjs::Value> args) -> compose::Element;
    auto event(compose::Action<bool()> action) -> vecjs::Root;
    template <class Policy, class T>
    auto argument(const T &value) -> vecjs::Root {
        if constexpr (rstd::mtp::same_as<T, compose::Action<bool()>>) {
            return event(value);
        } else {
            ref<str> path {};
            if constexpr (requires { Policy::path(0); })
                path = Policy::path(0);
            return checked(vecjs::host::encode_native<T, Policy>(realm(), value, path));
        }
    }
};
}

export namespace vui::js {
struct PropGroups {
    bool root {}, editor {};
};

class NativeProps {
    const detail::Props &props_;
    auto realm() const -> vecjs::Realm &;
    auto read(ref<str> name) const -> vecjs::Root;
    auto decode(compose::Modifier *, const vecjs::Value &) const -> compose::Modifier;
    auto decode(compose::NodeRef *, const vecjs::Value &) const -> compose::NodeRef;
    auto decode(compose::LazyState *, const vecjs::Value &) const -> compose::LazyState;
    auto decode(compose::ScrollState *, const vecjs::Value &) const -> compose::ScrollState;
    auto decode(TextFieldBinding *, const vecjs::Value &) const -> TextFieldBinding;

    template <class... Policy, class R, class... A>
    auto bind(compose::Action<R(A...)> *, ref<str> name, vecjs::Value value) const -> compose::Action<R(A...)> {
        static_assert(rstd::mtp::same_as<R, void> || rstd::mtp::same_as<R, compose::ComposeResult<empty>>);
        return [fn = detail::BoundCallback(props_, name, rstd::move(value), false)](A... args) mutable -> R {
            auto send = [&]() -> compose::ComposeResult<empty> {
                if (!fn.active())
                    return Ok(empty {});
                try {
                    if constexpr (!sizeof...(Policy) || !sizeof...(A))
                        return fn.invoke({ fn.template argument<void>(args).get()... });
                    else
                        return fn.invoke({ fn.template argument<Policy>(args).get()... });
                } catch (compose::ComposeError &failure) {
                    failure.stage = compose::ComposeStage::Action;
                    return Err(rstd::move(failure));
                }
            };
            auto result = send();
            if constexpr (rstd::mtp::same_as<R, void>) {
                if (!result)
                    fn.report(result.unwrap_err());
            } else
                return result;
        };
    }

    template <class... Policy, class... A>
    auto bind(compose::ContentFor<A...> *, ref<str> name, vecjs::Value value) const -> compose::ContentFor<A...> {
        return [fn = detail::BoundCallback(props_, name, rstd::move(value), true)](compose::CompositionContext &scope, A... args) mutable {
            compose::require(fn.active(), "expired JS content"_str);
            if (!fn.callable)
                return fn.render(scope, {});
            if constexpr (!sizeof...(Policy) || !sizeof...(A))
                return fn.render(scope, { fn.template argument<void>(args).get()... });
            else
                return fn.render(scope, { fn.template argument<Policy>(args).get()... });
        };
    }

    template <class... Policy, class S>
    auto bind(compose::OptionalAction<S> *, ref<str> name, vecjs::Value value) const -> compose::OptionalAction<S> {
        return bind<Policy...>(static_cast<compose::Action<S> *>(nullptr), name, rstd::move(value));
    }
    template <class... Policy, class... A>
    auto bind(compose::OptionalContentFor<A...> *, ref<str> name, vecjs::Value value) const -> compose::OptionalContentFor<A...> {
        return bind<Policy...>(static_cast<compose::ContentFor<A...> *>(nullptr), name, rstd::move(value));
    }
    template <class T, class Policy = void>
    auto decode_value(ref<str> name, const vecjs::Value &value) const -> T {
        if constexpr (requires { Policy::path(0); })
            name = Policy::path(0);
        auto decoded = vecjs::host::decode_native<T, Policy>(realm(), value, name);
        if (decoded.is_err())
            compose::require(false, decoded.unwrap_err().as_str());
        return decoded.unwrap();
    }

  public:
    explicit NativeProps(const detail::Props &props) : props_(props) {}
    NativeProps(const NativeProps &) = delete;
    void validate(ref<str> component, rstd::initializer_list<ref<str>> fields, PropGroups groups = {}) const;
    template <class T, class... Policy>
    auto optional(ref<str> name) const -> Option<T> {
        auto root = read(name);
        auto value = root.get();
        if (value.is_undefined())
            return None<T>();
        auto type = static_cast<T *>(nullptr);
        if constexpr (requires { bind<Policy...>(type, name, value); })
            return Some(bind<Policy...>(type, name, value));
        else if constexpr (requires { decode(type, value); })
            return Some(decode(type, value));
        else
            return Some(decode_value<T, Policy...>(name, value));
    }

    template <class T, class... Policy>
    auto required(ref<str> name) const -> T {
        auto value = optional<T, Policy...>(name);
        if (!value)
            compose::require(false, rstd::format("missing property {}", name).as_str());
        return value.unwrap();
    }
    // Apply to a single component root. Composite editors route keys and focus to their editor.
    auto bind_root(compose::Element, compose::CompositionContext &) const -> compose::Element;
    auto bind_outer(compose::Element, compose::CompositionContext &) const -> compose::Element;
    auto text_field(compose::CompositionContext &) const -> TextFieldProps;
    auto basic_text_field(compose::CompositionContext &, compose::OptionalAction<compose::TextFieldImageAction::Signature> image_pasted = {}) const -> compose::Element;
    auto has(ref<str> name) const -> bool;
    auto string(ref<str> name) const -> String;
    auto integer(ref<str> name) const -> i32;
    auto text(ref<str> name) const -> String;
    auto number(ref<str> name, Scalar fallback = 0) const -> Scalar;
    auto boolean(ref<str> name, bool fallback = false) const -> bool;
    auto action(ref<str> name) const -> compose::Action<compose::ComposeResult<empty>()>;
    auto content(ref<str> name = "children"_str) const -> compose::Content;
    // Uses the same items, item and optional itemKey properties as LazyColumn.
    auto lazy_content() const -> compose::LazyContent;
};

using NativeView = auto (*)(const NativeProps &, compose::CompositionContext &) -> compose::Element;
struct NativeComponent {
    ref<str> name;
    NativeView render;
};

using NativeFunction = vecjs::host::NativeFunction;
using vecjs::host::NativeRecord;
using vecjs::host::NativeMember;
using vecjs::host::NativeEnum;
using vecjs::host::NativeCase;
using vecjs::host::NativeConversion;

struct Message {
    ref<str> name;
    unsigned arity;
    String (*format)(ref<str>, slice<vecjs::Value>);

  private:
    template <class T>
    static auto argument(const vecjs::Value &value) -> T {
        auto decoded = vecjs::host::decode_native<T>(value);
        if (!decoded)
            compose::require(false, decoded.unwrap_err());
        return decoded.unwrap();
    }
    template <auto Fn, class... Args, rstd::size_t... I>
    static constexpr auto bind(ref<str> name, String (*)(ref<str>, Args...), rstd::mtp::index_sequence<I...>) -> Message {
        return { name, sizeof...(Args), [](ref<str> locale, slice<vecjs::Value> args) {
                    return Fn(locale, argument<Args>(args[usize(I)])...);
                } };
    }
    template <auto Fn, class... Args>
    static constexpr auto bind(ref<str> name, String (*)(ref<str>, Args...)) -> Message {
        return bind<Fn>(name, Fn, rstd::mtp::make_index_sequence<sizeof...(Args)> {});
    }

  public:
    template <auto Fn>
    static constexpr auto bind(ref<str> name) -> Message { return bind<Fn>(name, Fn); }
};

struct MessageBundle {
    slice<ref<str>> locales;
    slice<Message> entries;
};

struct NativeModule {
    vecjs::host::NativeModule host;
    slice<NativeComponent> components {};
    Option<MessageBundle> messages {};

    constexpr NativeModule(vecjs::host::NativeModule host, slice<NativeComponent> components = {})
        : host(host), components(components) {}
    constexpr NativeModule(ref<str> name, slice<NativeComponent> components = {}, slice<NativeFunction> functions = {})
        : host { name, functions }, components(components) {}
};

// Generated locale tags and message descriptors have static storage.
inline auto message_module(ref<str> name, slice<ref<str>> locales, slice<Message> entries) -> NativeModule {
    NativeModule module(name);
    module.messages = Some(MessageBundle { locales, entries });
    return module;
}
}
