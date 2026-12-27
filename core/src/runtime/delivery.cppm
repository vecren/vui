export module vui:runtime.delivery;
import :types;
import :runtime.wakeup;
import rstd;
using namespace rstd::prelude;
using rstd::rc::Rc;

export namespace vui {
enum class UiDelivery { Fifo,
                        Latest };
struct UiDeliveryLimits {
    usize capacity { 1024 }, per_advance { 64 };
};
enum class UiSendError { Closed,
                         Stale,
                         Full };
template <class T>
struct UiSendFailure {
    UiSendError error;
    T message;
};
struct UiSendStatus {
    bool replaced {};
    Option<FrameWakeResult> wake;
};
template <class T>
class UiSender;
template <class T>
class UiReceiver;
class UiSession;
}

namespace vui::detail {
struct DeliveryAddress {
    Serial id {}, generation { 1 };
};
struct DeliveryPayload {
    virtual ~DeliveryPayload() = default;
};
template <class T>
struct DeliveryValue final : DeliveryPayload {
    T value;
    explicit DeliveryValue(T input) : value(rstd::move(input)) {}
};
struct DeliveryHandler {
    virtual ~DeliveryHandler() = default;
    virtual auto apply(DeliveryPayload &) -> Result<empty, UiError> = 0;
};
template <class F, class... Args>
auto apply_message(F &handler, Args &&...args) -> Result<empty, UiError> {
    if constexpr (rstd::mtp::same_as<decltype(handler(rstd::forward<Args>(args)...)), void>) {
        handler(rstd::forward<Args>(args)...);
        return Ok(empty {});
    } else {
        return handler(rstd::forward<Args>(args)...);
    }
}
template <class T, class F>
struct TypedDeliveryHandler final : DeliveryHandler {
    F handler;
    explicit TypedDeliveryHandler(F callback) : handler(rstd::move(callback)) {}
    auto apply(DeliveryPayload &payload) -> Result<empty, UiError> override {
        return apply_message(handler, rstd::move(static_cast<DeliveryValue<T> &>(payload).value));
    }
};

class DeliveryQueue {
    struct Route {
        UiDelivery mode;
        Serial generation { 1 }, first {}, last {};
    };
    struct Item {
        Serial receiver;
        Box<DeliveryPayload> data;
        Serial next {};
    };
    struct Wake {
        FrameWaker waker;
        Serial ticket;
    };
    struct Queue {
        rstd::collections::BTreeMap<Serial, Route> routes;
        rstd::collections::BTreeMap<Serial, Item> items;
        Serial next_receiver { 1 }, next_item { 1 }, ticket {};
        Option<FrameWaker> waker;
        bool closed {}, draining {}, armed {};

        auto schedule() -> Option<Wake>;
        auto pop(Route &route) -> Item;
    };
    UiDeliveryLimits limits_;
    rstd::sync::Mutex<Queue> queue_;
    rstd::sync::atomic::Atomic<bool> pending_ { false };
    auto wake(Option<Wake> request) const -> Option<FrameWakeResult>;
    void finish() const;

  public:
    explicit DeliveryQueue(UiDeliveryLimits limits) : limits_(limits) {}
    auto pending() const -> bool { return pending_.load(rstd::sync::atomic::Ordering::Acquire); }
    auto add(UiDelivery mode) const -> Result<DeliveryAddress, UiError>;
    auto retire(DeliveryAddress &address, bool renew) const -> Result<empty, UiError>;
    auto current(DeliveryAddress address) const -> bool;
    auto send(DeliveryAddress address, Box<DeliveryPayload> &payload) const -> Result<UiSendStatus, UiSendError>;
    auto request_wake() const -> Option<FrameWakeResult>;
    void set_waker(Option<FrameWaker> waker) const;
    void close() const;
    using Handlers = rstd::collections::BTreeMap<Serial, Rc<DeliveryHandler>>;
    auto drain(const Handlers &handlers) const -> Result<empty, UiError>;
};

// Only the queue is shared with producers. Handler captures stay on the UI thread.
class DeliveryOwner {
    rstd::thread::ThreadId thread { rstd::thread::current_id() };
    DeliveryQueue::Handlers handlers;

  public:
    rstd::sync::Arc<DeliveryQueue> queue;
    explicit DeliveryOwner(UiDeliveryLimits limits = {}) : queue(rstd::sync::Arc<DeliveryQueue>::make(limits)) {}
    auto local() const -> bool { return thread == rstd::thread::current_id(); }
    auto add(UiDelivery mode, Rc<DeliveryHandler> handler) -> Result<DeliveryAddress, UiError>;
    void disconnect(DeliveryAddress address);
    auto drain() -> Result<empty, UiError> { return queue->drain(handlers); }
    void close();
};
} // namespace vui::detail

export namespace vui {
// T must own its contents and support transfer and destruction on either thread.
template <class T>
class UiSender {
    static_assert(!rstd::mtp::is_ref<T> && !rstd::mtp::is_ptr<T>);
    rstd::sync::Arc<detail::DeliveryQueue> queue_;
    detail::DeliveryAddress address_;
    friend class UiReceiver<T>;
    UiSender(rstd::sync::Arc<detail::DeliveryQueue> queue, detail::DeliveryAddress address)
        : queue_(rstd::move(queue)), address_(address) {}

  public:
    UiSender(const UiSender &other) : queue_(other.queue_.clone()), address_(other.address_) {}
    UiSender(UiSender &&) = default;
    auto operator=(const UiSender &other) -> UiSender & {
        if (this != &other) {
            queue_ = other.queue_.clone();
            address_ = other.address_;
        }
        return *this;
    }
    auto operator=(UiSender &&) -> UiSender & = default;
    auto current() const -> bool { return queue_ && queue_->current(address_); }
    auto request_wake() const -> Option<FrameWakeResult> {
        return queue_ ? queue_->request_wake() : None<FrameWakeResult>();
    }
    // Acceptance transfers ownership even when waking the event loop fails.
    auto try_send(T message) const -> Result<UiSendStatus, UiSendFailure<T>> {
        if (!queue_)
            return Err(UiSendFailure<T> { UiSendError::Closed, rstd::move(message) });
        auto value = Box<detail::DeliveryValue<T>>::make(rstd::move(message));
        auto data = Box<detail::DeliveryPayload>::from_raw(rstd::move(value).into_raw().template cast<detail::DeliveryPayload>());
        auto result = queue_->send(address_, data);
        if (result.is_err())
            return Err(UiSendFailure<T> { result.unwrap_err(), rstd::move(static_cast<detail::DeliveryValue<T> &>(*data).value) });
        return Ok(result.unwrap());
    }
};

// Keep the receiver on the UI thread. Only sender copies may cross threads.
template <class T>
class UiReceiver {
    rstd::rc::Weak<detail::DeliveryOwner> owner_;
    UiSender<T> sender_;
    friend class UiSession;
    UiReceiver(const Rc<detail::DeliveryOwner> &owner, detail::DeliveryAddress address)
        : owner_(owner.downgrade()), sender_(owner->queue.clone(), address) {}

  public:
    UiReceiver(const UiReceiver &) = delete;
    UiReceiver(UiReceiver &&) = default;
    auto operator=(UiReceiver &&other) -> UiReceiver & {
        if (this != &other) {
            disconnect();
            owner_ = rstd::move(other.owner_);
            sender_ = rstd::move(other.sender_);
        }
        return *this;
    }
    ~UiReceiver() { disconnect(); }
    auto sender() const -> UiSender<T> { return sender_; }
    auto alive() const -> bool { return sender_.current(); }
    auto renew() -> Result<UiSender<T>, UiError> {
        auto owner = owner_.upgrade();
        if (!owner)
            return Err(UiError::Cancelled);
        if (!(*owner)->local())
            return Err(UiError::Routing);
        auto renewed = sender_.queue_->retire(sender_.address_, true);
        if (renewed.is_err())
            return Err(renewed.unwrap_err());
        return Ok(sender());
    }
    void disconnect() {
        auto owner = owner_.upgrade();
        owner_ = {};
        if (owner)
            owner->get()->disconnect(sender_.address_);
    }
};
} // namespace vui
