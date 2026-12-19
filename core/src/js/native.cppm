export module vui.js:native;
import vui.compose;
import vecjs;
import vecjs.host;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vui::js::detail {
struct Props;
struct Engine;
}

export namespace vui::js {
class NativeProps {
    const detail::Props &props_;
    auto runtime() const -> vecjs::Runtime &;
    auto read(ref<str> name) const -> vecjs::Execution;
    auto bind_action(ref<str> name, vecjs::Value value) const -> compose::Action<compose::ComposeResult<empty>()>;
    auto bind_content(vecjs::Value value) const -> compose::Content;

  public:
    explicit NativeProps(const detail::Props &props) : props_(props) {}
    NativeProps(const NativeProps &) = delete;
    template <class T, class Policy = void>
    auto optional(ref<str> name) const -> Option<T> {
        auto execution = read(name);
        const auto &value = execution.completion().value();
        if (!value || value->is_Undefined())
            return None<T>();
        if constexpr (rstd::mtp::same_as<T, compose::Action<compose::ComposeResult<empty>()>>)
            return Some(bind_action(name, *value));
        else if constexpr (rstd::mtp::same_as<T, compose::Content>)
            return Some(bind_content(*value));
        else {
            auto path = name;
            if constexpr (requires { Policy::path(0); })
                path = Policy::path(0);
            auto decoded = vecjs::host::decode_native<T, Policy>(runtime(), *value, path);
            if (decoded.is_err())
                compose::require(false, decoded.unwrap_err().as_str());
            return Some(decoded.unwrap());
        }
    }

    template <class T, class Policy = void>
    auto required(ref<str> name) const -> T {
        auto value = optional<T, Policy>(name);
        if (!value)
            compose::require(false, rstd::format("missing property {}", name).as_str());
        return value.unwrap();
    }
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
