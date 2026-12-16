module vui;
import :runtime.delivery;
import :runtime.wakeup;
import rstd;
using namespace rstd::prelude;
using rstd::sync::atomic::Ordering;

namespace vui::detail {
auto DeliveryQueue::Queue::schedule() -> Option<Wake> {
    if (armed || draining || closed || items.is_empty() || !waker)
        return None();
    armed = true;
    return Some(Wake { FrameWaker(*waker), ++ticket });
}

// The map orders all messages. Per-receiver links let cancellation skip unrelated work.
auto DeliveryQueue::Queue::pop(Route &route) -> Item {
    auto item = items.remove(route.first).unwrap();
    route.first = item.next;
    if (!route.first)
        route.last = 0;
    return item;
}

auto DeliveryQueue::wake(Option<Wake> request) const -> Option<FrameWakeResult> {
    if (!request)
        return None();
    auto result = request->waker.request();
    if (result == FrameWakeResult::Failed || result == FrameWakeResult::Closed) {
        auto queue = queue_.lock().unwrap();
        if (queue->ticket == request->ticket)
            queue->armed = false;
    }
    return Some(FrameWakeResult(result));
}

auto DeliveryQueue::request_wake() const -> Option<FrameWakeResult> {
    Option<Wake> request;
    {
        auto queue = queue_.lock().unwrap();
        request = queue->schedule();
    }
    return wake(rstd::move(request));
}

void DeliveryQueue::set_waker(Option<FrameWaker> waker) const {
    Option<Wake> request;
    {
        auto queue = queue_.lock().unwrap();
        if (queue->closed)
            return;
        rstd::mem::swap(queue->waker, waker);
        queue->armed = false;
        request = queue->schedule();
    }
    wake(rstd::move(request));
}

auto DeliveryQueue::add(UiDelivery mode) const -> Result<DeliveryAddress, UiError> {
    auto queue = queue_.lock().unwrap();
    if (queue->closed)
        return Err(UiError::Cancelled);
    if (limits_.capacity == usize() || limits_.per_advance == usize())
        return Err(UiError::InvalidValue);
    if (queue->next_receiver == ~Serial {} || queue->routes.len() >= usize(4096))
        return Err(UiError::Limit);
    auto id = queue->next_receiver++;
    queue->routes.insert(id, Route { mode });
    return Ok(DeliveryAddress { id });
}

auto DeliveryQueue::retire(DeliveryAddress &address, bool renew) const -> Result<empty, UiError> {
    Vec<Item> retired;
    auto queue = queue_.lock().unwrap();
    auto entry = queue->routes.get_mut(address.id);
    if (!entry || (**entry).generation != address.generation)
        return Err(UiError::Cancelled);
    auto &route = **entry;
    if (renew && route.generation == ~Serial {})
        return Err(UiError::Limit);
    while (route.first)
        retired.push(queue->pop(route));
    if (renew)
        address.generation = ++route.generation;
    else
        queue->routes.remove(address.id);
    if (queue->items.is_empty()) {
        queue->armed = false;
        pending_.store(false, Ordering::Release);
    }
    return Ok(empty {});
}

auto DeliveryQueue::current(DeliveryAddress address) const -> bool {
    auto queue = queue_.lock().unwrap();
    auto entry = queue->routes.get(address.id);
    return entry && (**entry).generation == address.generation;
}

auto DeliveryQueue::send(DeliveryAddress address, Box<DeliveryPayload> &payload) const -> Result<UiSendStatus, UiSendError> {
    Option<Item> replaced;
    Option<Wake> request;
    {
        auto queue = queue_.lock().unwrap();
        auto entry = queue->routes.get_mut(address.id);
        if (!entry)
            return Err(UiSendError::Closed);
        auto &route = **entry;
        if (route.generation != address.generation)
            return Err(UiSendError::Stale);
        if (queue->next_item == ~Serial {})
            return Err(UiSendError::Full);
        if (route.mode == UiDelivery::Latest && route.first)
            replaced = Some(queue->pop(route));
        else if (queue->items.len() >= limits_.capacity)
            return Err(UiSendError::Full);
        auto serial = queue->next_item++;
        if (route.last)
            queue->items.get_mut(route.last).unwrap()->next = serial;
        else
            route.first = serial;
        route.last = serial;
        queue->items.insert(serial, Item { address.id, rstd::move(payload) });
        pending_.store(true, Ordering::Release);
        request = queue->schedule();
    }
    return Ok(UiSendStatus { replaced.is_some(), wake(rstd::move(request)) });
}

void DeliveryQueue::finish() const {
    Option<Wake> request;
    {
        auto queue = queue_.lock().unwrap();
        queue->draining = false;
        request = queue->schedule();
    }
    wake(rstd::move(request));
}

auto DeliveryQueue::drain(const Handlers &handlers) const -> Result<empty, UiError> {
    if (!pending())
        return Ok(empty {});
    Serial cutoff;
    {
        auto queue = queue_.lock().unwrap();
        queue->draining = true;
        queue->armed = false;
        cutoff = queue->next_item;
    }
    struct Guard {
        const DeliveryQueue &queue;
        ~Guard() { queue.finish(); }
    } guard { *this };
    for (usize i {}; i < limits_.per_advance; ++i) {
        Option<Item> message;
        {
            auto queue = queue_.lock().unwrap();
            auto first = queue->items.first_key_value();
            if (!first || *first->get<0>() >= cutoff)
                break;
            auto route = queue->routes.get_mut(first->get<1>()->receiver).unwrap();
            message = Some(queue->pop(*route));
            if (queue->items.is_empty())
                pending_.store(false, Ordering::Release);
        }
        auto found = handlers.get(message->receiver);
        if (!found)
            continue;
        auto handler = (**found).clone();
        auto result = handler.get()->apply(*message->data);
        if (result.is_err())
            return result;
    }
    return Ok(empty {});
}

void DeliveryQueue::close() const {
    Queue retired;
    auto queue = queue_.lock().unwrap();
    if (queue->closed)
        return;
    rstd::mem::swap(retired, *queue);
    queue->closed = true;
    pending_.store(false, Ordering::Release);
}

auto DeliveryOwner::add(UiDelivery mode, Rc<DeliveryHandler> handler) -> Result<DeliveryAddress, UiError> {
    auto address = queue->add(mode);
    if (address.is_ok())
        handlers.insert(address->id, rstd::move(handler));
    return address;
}

void DeliveryOwner::disconnect(DeliveryAddress address) {
    queue->retire(address, false);
    handlers.remove(address.id);
}

void DeliveryOwner::close() {
    queue->close();
    auto retired = rstd::exchange(handlers, {});
}
} // namespace vui::detail
