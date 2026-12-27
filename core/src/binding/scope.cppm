export module vui:binding.scope;
import :types;
import :runtime.wakeup;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::alloc::SharedAllocator;

export namespace vui {
struct BindingOwner {
    bool open { true };
    Serial disconnect_revision {};
    Option<FrameWaker> waker;
    SharedAllocator allocator;
};
struct BindingState {
    bool active { true };
    rstd::rc::Weak<BindingOwner> owner;
    using Check = Box<rstd::dyn<rstd::Fn<bool()>>, SharedAllocator>;
    using Disconnect = Box<rstd::dyn<rstd::Fn<void()>>, SharedAllocator>;
    Option<Check> available;
    Option<Disconnect> on_disconnect;
    BindingState(rstd::rc::Weak<BindingOwner> source, Option<Check> receiver = {})
        : owner(rstd::move(source)), available(rstd::move(receiver)) {}
    auto alive() const -> bool {
        auto source = owner.upgrade();
        return active && source.is_some() && source->get()->open && (!available || (**available)());
    }
    void disconnect() {
        if (!active)
            return;
        active = false;
        auto source = owner.upgrade();
        if (source.is_some() && source->get()->open) {
            ++source->get()->disconnect_revision;
            if (on_disconnect)
                (**on_disconnect)();
            if (source->get()->waker)
                source->get()->waker->request();
        }
    }
};
class BindingGuard {
    rstd::rc::Weak<BindingState> state_;
    friend class UiDocument;
    friend class UiStateBindings;
    friend class BindingRegistry;
    auto requires_poll() const -> bool {
        auto state = state_.upgrade();
        return state && state->get()->available.is_some();
    }
    template <class F>
    void notify_disconnect(F callback) const {
        if (auto state = state_.upgrade(); state) {
            if (auto owner = state->get()->owner.upgrade(); owner)
                state->get()->on_disconnect = Some(
                    BindingState::Disconnect::make_in(owner->get()->allocator.clone(), rstd::move(callback)));
        }
    }

  public:
    BindingGuard() = default;
    explicit BindingGuard(rstd::rc::Weak<BindingState> state) : state_(rstd::move(state)) {}
    auto alive() const -> bool {
        auto state = state_.upgrade();
        return state.is_some() && state->get()->alive();
    }
    void disconnect() const {
        auto state = state_.upgrade();
        if (state.is_some())
            state->get()->disconnect();
    }
    auto same_binding(const BindingGuard &other) const -> bool {
        auto state = state_.upgrade(), previous = other.state_.upgrade();
        return state.is_some() && previous.is_some() && state->get() == previous->get();
    }
};
class Binding {
    Rc<BindingState> state_;

  public:
    Binding() = default;
    explicit Binding(Rc<BindingState> state) : state_(rstd::move(state)) {}
    Binding(const Binding &) = delete;
    auto operator=(const Binding &) -> Binding & = delete;
    Binding(Binding &&) = default;
    auto operator=(Binding &&other) -> Binding & {
        if (this != &other) {
            disconnect();
            state_ = rstd::move(other.state_);
        }
        return *this;
    }
    ~Binding() { disconnect(); }
    auto guard() const -> BindingGuard { return BindingGuard(state_.downgrade()); }
    auto alive() const -> bool { return state_ && state_.get()->alive(); }
    void disconnect() {
        if (state_)
            state_.get()->disconnect();
    }
};
// The scope owns a strong receiver until all its registrations have been disconnected.
template <class T>
class BindingReceiver {
    friend class BindingRegistry;
    Rc<T> receiver_;
    Vec<BindingGuard, SharedAllocator> guards_;

  public:
    explicit BindingReceiver(T value) : receiver_(rstd::rc::make_rc<T>(rstd::move(value))) {}
    BindingReceiver(T value, rstd::alloc::SharedAllocator allocator)
        : receiver_(rstd::rc::make_rc_in<T>(allocator.clone(), rstd::move(value))),
          guards_(rstd::move(allocator)) {}
    BindingReceiver(const BindingReceiver &) = delete;
    ~BindingReceiver() {
        for (const auto &guard : guards_)
            guard.disconnect();
    }
    auto get() -> T * { return receiver_.get(); }
    auto get() const -> const T * { return receiver_.get(); }
    auto downgrade() const -> rstd::rc::Weak<T> { return receiver_.downgrade(); }
};
class BindingRegistry {
    Rc<BindingOwner> owner_;

  public:
    BindingRegistry() : BindingRegistry(SharedAllocator {}) {}
    explicit BindingRegistry(SharedAllocator allocator)
        : owner_(rstd::rc::make_rc_in<BindingOwner>(allocator.clone(),
                                                    BindingOwner { .allocator = allocator.clone() })) {}
    BindingRegistry(const BindingRegistry &) = delete;
    ~BindingRegistry() { close(); }
    template <class F>
    auto make(F available) -> Binding {
        if (!owner_.get()->open)
            return {};
        auto check = BindingState::Check::make_in(owner_->allocator.clone(), rstd::move(available));
        return Binding(rstd::rc::make_rc_in<BindingState>(
            owner_->allocator.clone(),
            owner_.downgrade(),
            Some(rstd::move(check))));
    }
    template <class T>
    auto make(rstd::rc::Weak<T> receiver) -> Binding {
        return make([receiver = rstd::move(receiver)] {
            return !receiver.expired();
        });
    }
    auto make() -> Binding {
        if (!owner_->open)
            return {};
        return Binding(rstd::rc::make_rc_in<BindingState>(owner_->allocator.clone(), owner_.downgrade()));
    }
    template <class T>
    auto make(BindingReceiver<T> &receiver) -> Binding {
        auto binding = make();
        if (binding.alive()) {
            receiver.guards_.retain([](const BindingGuard &guard) {
                return guard.alive();
            });
            receiver.guards_.push(binding.guard());
        }
        return binding;
    }
    auto open() const -> bool { return owner_->open; }
    auto tracks_disconnect(const BindingGuard &guard) const -> bool {
        auto state = guard.state_.upgrade();
        if (!state || state->get()->available)
            return false;
        auto owner = state->get()->owner.upgrade();
        return owner && owner->get() == owner_.get();
    }
    auto disconnect_revision() const -> Serial { return owner_->disconnect_revision; }
    void set_waker(Option<FrameWaker> waker) { owner_.get()->waker = rstd::move(waker); }
    auto wake() -> FrameWakeResult {
        return owner_.get()->open && owner_.get()->waker.is_some() ? owner_.get()->waker->request()
                                                                   : FrameWakeResult::Closed;
    }
    void close() {
        if (!owner_->open)
            return;
        ++owner_.get()->disconnect_revision;
        owner_.get()->open = false;
        owner_.get()->waker = None();
    }
};
} // namespace vui
