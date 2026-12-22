export module vui.compose:environment;
import :types;
import vui;
import :inputs;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui::compose {
struct LocalValue {
    virtual ~LocalValue() = default;
    virtual auto type() const -> rstd::any::TypeId = 0;
    virtual auto equal(const LocalValue &) const -> bool = 0;
};
template <class T>
struct LocalStored final : LocalValue {
    using Traits = InputTraits<T>;
    typename Traits::Stored value;
    explicit LocalStored(typename Traits::Stored source) : value(rstd::move(source)) {}
    auto type() const -> rstd::any::TypeId override { return rstd::any::TypeId::of<T>(); }
    auto equal(const LocalValue &other) const -> bool override {
        if (other.type() != type())
            return false;
        if constexpr (ParameterEquality<T>::comparable && rstd::mtp::same_as<typename Traits::Stored, T>)
            return ParameterEquality<T>::equal(value, static_cast<const LocalStored &>(other).value);
        else
            return false;
    }
};
template <class T>
class CompositionLocal;
template <class T>
class ModifierLocal;
class CompositionEnvironment;
template <class T>
class LocalSnapshot {
    Rc<LocalValue> value_;
    friend class CompositionEnvironment;
    friend class CompositionContext;
    friend class ModifierLocal<T>;
    explicit LocalSnapshot(Rc<LocalValue> value) : value_(rstd::move(value)) {}

  public:
    auto value() const -> decltype(auto) {
        return InputTraits<T>::replay(static_cast<const LocalStored<T> &>(*value_).value);
    }
    auto owned() const -> typename InputTraits<T>::Stored {
        return compiler::retain<typename InputTraits<T>::Stored>(static_cast<const LocalStored<T> &>(*value_).value);
    }
};
class LocalBinding {
    Serial identity_;
    Rc<LocalValue> value_;
    template <class T>
    friend class CompositionLocal;
    friend class CompositionEnvironment;
    friend class CompositionContext;
    friend class BehaviorContext;
    friend class CompositionRuntime;
    LocalBinding(Serial identity, Rc<LocalValue> value) : identity_(identity), value_(rstd::move(value)) {}

  public:
    LocalBinding(const LocalBinding &) = default;
    LocalBinding(LocalBinding &&) = default;
    auto operator=(const LocalBinding &) -> LocalBinding & = default;
    auto operator=(LocalBinding &&) -> LocalBinding & = default;
    auto identity() const -> Serial { return identity_; }
    auto same_value(const LocalBinding &other) const -> bool;
};
template <class T>
class CompositionLocal {
    Serial identity_ { new_session() };
    Rc<LocalValue> default_;
    friend class CompositionContext;
    friend class CompositionEnvironment;
    friend class BehaviorContext;
    auto fallback() const -> LocalBinding { return LocalBinding(identity_, default_.clone()); }
    template <class A>
    static auto capture(A &&value) -> Rc<LocalValue> {
        return Rc<LocalValue>(new LocalStored<T>(InputTraits<T>::capture(rstd::forward<A>(value))));
    }

  public:
    template <class A>
        requires(!rstd::mtp::same_as<rstd::mtp::decay<A>, CompositionLocal>)
    explicit CompositionLocal(A &&value) : default_(capture(rstd::forward<A>(value))) {}
    CompositionLocal(const CompositionLocal &) = default;
    CompositionLocal(CompositionLocal &&) = default;
    auto operator=(const CompositionLocal &) -> CompositionLocal & = default;
    auto operator=(CompositionLocal &&) -> CompositionLocal & = default;
    template <class A>
    auto provides(A &&value) const -> LocalBinding {
        return LocalBinding(identity_, capture(rstd::forward<A>(value)));
    }
    auto same_instance(const CompositionLocal &other) const -> bool { return identity_ == other.identity_; }
};
struct LocalRead {
    LocalBinding fallback, value;
};
struct LocalEnvironmentData {
    Vec<LocalBinding> values;
};
class CompositionEnvironment {
    Rc<LocalEnvironmentData> data_;
    friend class CompositionContext;
    friend class BehaviorContext;
    friend class CompositionRuntime;
    auto resolve(const LocalBinding &) const -> const LocalBinding &;

  public:
    template <class T>
    auto observe(const CompositionLocal<T> &local, Option<LocalRead> &read) const -> LocalSnapshot<T> {
        auto fallback = local.fallback();
        auto value = resolve(fallback);
        read = Some(LocalRead { rstd::move(fallback), value });
        return LocalSnapshot<T>(value.value_.clone());
    }
    auto extended(slice<LocalBinding>) const -> ComposeResult<CompositionEnvironment>;
    auto changed(slice<LocalRead>) const -> bool;
};

template <class T>
class ModifierLocal {
    vui::state::Value<Rc<LocalValue>> value_;
    friend class BehaviorContext;
    explicit ModifierLocal(vui::state::Value<Rc<LocalValue>> value) : value_(rstd::move(value)) {}

  public:
    // Measure, placement, and paint register reads with their existing state scope.
    auto read() const -> Result<LocalSnapshot<T>, vui::state::StateError> {
        auto value = vui::state::read(value_);
        if (value.is_err())
            return Err(value.unwrap_err());
        return Ok(LocalSnapshot<T>(value->value().clone()));
    }

    // Schedule work from the invalidation callback, then read outside the notification.
    template <class F>
    auto watch(F schedule) const -> Result<vui::state::Subscription, vui::state::StateError> {
        return value_.graph().watch(value_, rstd::move(schedule));
    }
};

template <class T>
struct ParameterEquality<CompositionLocal<T>> : compiler::InstanceEquality<CompositionLocal<T>> {};
}

namespace vui::compose {
struct ModifierLocalSource {
    LocalRead read;
    vui::state::Cell<Rc<LocalValue>> source;
};
}
