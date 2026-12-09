export module vui.compose:inputs;
import :types;
import vui;
using namespace rstd::prelude;

export namespace vui::compose {
template <class T>
struct StableValue {
    T value;
    friend auto operator==(const StableValue &, const StableValue &) -> bool = default;
};
template <class T>
class Borrowed {
    T *value_;

  public:
    explicit Borrowed(T &value) : value_(&value) {}
    auto get() const -> T & { return *value_; }
    auto operator->() const -> T * { return value_; }
};
template <class T>
auto borrow(T &value) -> Borrowed<T> { return Borrowed<T>(value); }

namespace [[clang::annotate("vui.compose.runtime.v1")]] compiler {
template <class T>
inline constexpr bool input_stable = rstd::mtp::is_arithmetic<T> || rstd::mtp::is_enum<T>;
template <>
inline constexpr bool input_stable<Point> = true;
template <>
inline constexpr bool input_stable<Size> = true;
template <>
inline constexpr bool input_stable<Rect> = true;
template <>
inline constexpr bool input_stable<Transform> = true;
template <>
inline constexpr bool input_stable<Color> = true;
template <>
inline constexpr bool input_stable<String> = true;
template <class T>
inline constexpr bool input_stable<StableValue<T>> = requires(const T &a, const T &b) {
    { a == b } -> rstd::mtp::convertible_to<bool>;
};
template <class T, class A>
auto retain(A &&value) -> T {
    if constexpr (rstd::mtp::init<T, A &&>)
        return T(rstd::forward<A>(value));
    else
        return rstd::as<rstd::clone::Clone>(static_cast<const T &>(value)).clone();
}
template <class T>
struct InstanceEquality {
    static constexpr bool comparable = true;
    static auto equal(const T &a, const T &b) -> bool { return a.same_instance(b); }
};
}

template <class T>
struct ParameterEquality {
    static constexpr bool comparable = compiler::input_stable<T>;
    static auto equal(const T &a, const T &b) -> bool {
        if constexpr (rstd::Impled<T, rstd::cmp::PartialEq<T>>)
            return rstd::as<rstd::cmp::PartialEq<T>>(a).eq(b);
        else
            return a == b;
    }
};
template <class T>
struct ParameterEquality<Option<T>> {
    static constexpr bool comparable = ParameterEquality<T>::comparable;
    static auto equal(const Option<T> &a, const Option<T> &b) -> bool {
        return bool(a) == bool(b) && (!a || ParameterEquality<T>::equal(*a, *b));
    }
};

template <class P>
struct InputTraits {
    using Stored = rstd::mtp::rm_cvf<P>;
    template <class A>
    static auto capture(A &&value) -> Stored {
        return compiler::retain<Stored>(rstd::forward<A>(value));
    }
    static auto replay(const Stored &value) -> const Stored & { return value; }
};
template <class T>
struct InputTraits<const T &> : InputTraits<T> {};

template <>
struct InputTraits<String> {
    using Stored = String;
    template <class A>
    static auto capture(A &&value) -> Stored {
        return compiler::retain<String>(rstd::forward<A>(value));
    }
    static auto replay(const Stored &value) -> String { return value.clone(); }
};
template <>
struct InputTraits<const String &> : InputTraits<String> {
    static auto replay(const Stored &value) -> const String & { return value; }
};
template <class T>
struct InputTraits<Vec<T>> {
    using Stored = Vec<T>;
    static auto capture(Stored &&value) -> Stored { return rstd::move(value); }
    static auto capture(const Stored &value) -> Stored { return value.clone(); }
    static auto replay(const Stored &value) -> Stored { return value.clone(); }
};
template <class T>
struct InputTraits<const Vec<T> &> : InputTraits<Vec<T>> {
    static auto replay(const Vec<T> &value) -> const Vec<T> & { return value; }
};
template <class T>
struct InputTraits<Option<T>> {
    using Value = InputTraits<T>;
    using Stored = Option<typename Value::Stored>;
    static auto capture(Option<T> &&value) -> Stored {
        return value ? Some(Value::capture(value.unwrap())) : None();
    }
    static auto capture(const Option<T> &value) -> Stored {
        return value ? Some(Value::capture(*value)) : None();
    }
    static auto replay(const Stored &value) -> Option<T> {
        return value ? Some(T(Value::replay(*value))) : None();
    }
};
template <>
struct InputTraits<TextFormat> {
    using Stored = TextFormatValue;
    static auto capture(TextFormat format) -> Stored { return Stored(format); }
    static auto replay(const Stored &value) -> TextFormat { return value.view(); }
};
}
