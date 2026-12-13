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
inline constexpr bool input_stable<Insets> = true;
template <>
inline constexpr bool input_stable<PaddingValues> = true;
template <>
inline constexpr bool input_stable<Shape> = true;
template <>
inline constexpr bool input_stable<Transform> = true;
template <>
inline constexpr bool input_stable<Color> = true;
template <>
inline constexpr bool input_stable<String> = true;
template <>
inline constexpr bool input_stable<Key> = true;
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
// Keep the backing storage alive for as long as its identity is a dependency.
namespace compiler {
template <class T>
class IdentityInput {
    T owner_;

  public:
    explicit IdentityInput(T owner) : owner_(rstd::move(owner)) {}
    auto same_instance(const IdentityInput &other) const -> bool {
        if constexpr (requires { T::ptr_eq(owner_, other.owner_); })
            return T::ptr_eq(owner_, other.owner_);
        else
            return owner_.shares_value(other.owner_);
    }
};
}
template <class T>
struct ParameterEquality<compiler::IdentityInput<T>> : compiler::InstanceEquality<compiler::IdentityInput<T>> {};

template <class T>
auto by_identity(rstd::rc::Rc<const T> data) {
    return compiler::IdentityInput(rstd::move(data));
}
template <class T>
auto by_identity(vui::state::ValueSnapshot<T> data) {
    return compiler::IdentityInput(rstd::move(data));
}

template <>
struct ParameterEquality<NodeRef> : compiler::InstanceEquality<NodeRef> {};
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

template <class T>
struct InputTraits<initializer_list<T>> {
    using Stored = initializer_list<T>;
    static auto capture(Stored) -> Stored {
        static_assert(false, "compose cannot retain an initializer_list for replay. Pass an owning value");
        return {};
    }
    static auto replay(const Stored &value) -> const Stored & { return value; }
};
template <>
struct InputTraits<ref<str>> {
    using Stored = String;
    static auto capture(ref<str> value) -> Stored { return String::make(value); }
    static auto replay(const Stored &value) -> ref<str> { return value.as_str(); }
};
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
    using Value = InputTraits<T>;
    using Stored = Vec<typename Value::Stored>;
    template <class A>
    static auto capture(A &&values) -> Stored {
        if constexpr (rstd::mtp::same_as<Stored, Vec<T>>) {
            return compiler::retain<Stored>(rstd::forward<A>(values));
        } else {
            Stored stored;
            stored.reserve(values.len());
            for (auto &value : values)
                stored.push(Value::capture(value));
            return stored;
        }
    }
    static auto replay(const Stored &stored) -> Vec<T> {
        if constexpr (rstd::mtp::same_as<Stored, Vec<T>>) {
            return stored.clone();
        } else {
            Vec<T> values;
            values.reserve(stored.len());
            for (const auto &value : stored)
                values.push(compiler::retain<T>(Value::replay(value)));
            return values;
        }
    }
};
template <class T>
struct InputTraits<const Vec<T> &> : InputTraits<Vec<T>> {
    using Stored = typename InputTraits<Vec<T>>::Stored;
    static auto replay(const Stored &value) -> decltype(auto) {
        if constexpr (rstd::mtp::same_as<Stored, Vec<T>>)
            return value;
        else
            return InputTraits<Vec<T>>::replay(value);
    }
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
        return value ? Some(compiler::retain<T>(Value::replay(*value))) : None();
    }
};
template <>
struct InputTraits<TextFormat> {
    using Stored = TextFormatValue;
    static auto capture(TextFormat format) -> Stored { return Stored(format); }
    static auto replay(const Stored &value) -> TextFormat { return value.view(); }
};

namespace compiler {
template <class P>
using StoredParameter = typename InputTraits<P>::Stored;
template <class... P>
struct InputPack {
    using Parameters = rstd::tuple<StoredParameter<P>...>;
    static constexpr bool comparable = (ParameterEquality<StoredParameter<P>>::comparable && ...);

    template <class... A>
    static auto capture(A &&...args) -> Parameters {
        return Parameters(InputTraits<P>::capture(rstd::forward<A>(args))...);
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

class InputSnapshot {
    struct Values {
        virtual ~Values() = default;
        virtual auto type() const -> rstd::any::TypeId = 0;
        virtual auto equal(const Values &other) const -> bool = 0;
    };
    template <class... P>
    struct Snapshot final : Values {
        using Pack = compiler::InputPack<P...>;
        typename Pack::Parameters values;

        template <class... A>
        explicit Snapshot(A &&...args) : values(Pack::capture(rstd::forward<A>(args)...)) {}
        auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<Snapshot>(); }
        auto equal(const Values &other) const -> bool override {
            return other.type() == type() && Pack::equal(values, static_cast<const Snapshot &>(other).values);
        }
    };
    rstd::rc::Rc<Values> values_;

  public:
    InputSnapshot() = default;
    template <class... A>
        requires(sizeof...(A) > 0 && (!rstd::mtp::same_as<rstd::mtp::rm_cvf<A>, InputSnapshot> && ...) &&
                 compiler::InputPack<rstd::mtp::rm_cvf<A>...>::comparable)
    explicit InputSnapshot(A &&...args)
        : values_(rstd::rc::make_rc_as_in<Values, Snapshot<rstd::mtp::rm_cvf<A>...>>(
              detail::composition_allocator(), rstd::forward<A>(args)...)) {}
    friend auto operator==(const InputSnapshot &a, const InputSnapshot &b) -> bool {
        return a.values_ ? b.values_ && a.values_->equal(*b.values_) : !b.values_;
    }
};
}

class EffectKeys {
    compiler::InputSnapshot values_;

  public:
    EffectKeys() = default;
    template <class... A>
        requires(sizeof...(A) > 0 && (!rstd::mtp::same_as<rstd::mtp::rm_cvf<A>, EffectKeys> && ...) &&
                 compiler::InputPack<rstd::mtp::rm_cvf<A>...>::comparable)
    EffectKeys(A &&...args) : values_(rstd::forward<A>(args)...) {}
    friend auto operator==(const EffectKeys &, const EffectKeys &) -> bool = default;
};
template <>
inline constexpr bool compiler::input_stable<EffectKeys> = true;

class DynamicComponentType {
    compiler::InputSnapshot identity_;
    friend struct ElementData;
    friend struct SavedPathSegment;
    DynamicComponentType() = default;

  public:
    template <class T>
        requires(!rstd::mtp::same_as<T, DynamicComponentType> && compiler::input_stable<StableValue<T>>)
    explicit DynamicComponentType(T identity) : identity_(StableValue<T> { rstd::move(identity) }) {}
    friend auto operator==(const DynamicComponentType &, const DynamicComponentType &) -> bool = default;
};
}
