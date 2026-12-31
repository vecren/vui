module vui.host;
import :platform.linux.portal_task;
import :platform.linux.portal_protocol;
import :platform.linux.portal_actions;
import :platform.linux.portal_sessions;
import :desktop;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail::portal {
namespace {
constexpr auto desktop_path = "/org/freedesktop/portal/desktop"_str;
constexpr auto session_interface = "org.freedesktop.portal.Session"_str;
auto closed(const dbusto::Message &event) -> bool {
    return event.interface.as_str() == session_interface && event.member.as_str() == "Closed"_str;
}
}
auto method(ref<str> interface, ref<str> member, dbusto::Body body) -> dbusto::Message {
    return dbusto::method_call("org.freedesktop.portal.Desktop"_str, desktop_path, interface, member, rstd::move(body));
}
void Task::receive(const dbusto::Message &signal) const {
    if (signal.type != dbusto::MessageType::Signal)
        return;
    const bool reply = is_response(signal);
    const bool fix = signal.interface.as_str() == "org.freedesktop.portal.Location"_str &&
                     signal.member.as_str() == "LocationUpdated"_str && signal.path.as_str() == desktop_path;
    if (!reply && !(tracks_session && (fix || closed(signal))))
        return;
    {
        auto box = inbox.lock().unwrap();
        if (box->finished || (!box->owner.is_empty() && signal.sender != box->owner))
            return;
        if (reply && (!box->expecting || (!box->pending.is_empty() && signal.path != box->pending)))
            return;
        if (closed(signal) && !box->session.is_empty() && signal.path != box->session)
            return;
        if (fix) {
            if (box->session.is_empty() || signal.body.len() != usize(2))
                return;
            const auto &path = signal.body[usize()];
            if (!path.is_Path() || path.as_Path().value != box->session)
                return;
            box->signals.retain([](const dbusto::Message &queued) {
                return queued.member.as_str() != "LocationUpdated"_str;
            });
        }
        if (box->signals.len() >= usize(64)) {
            box->overflow = true;
        } else
            box->signals.push(signal.clone());
    }
    (void)changed.notifier().notify();
}
auto Task::finish(DesktopResult result) const -> bool {
    {
        auto box = inbox.lock().unwrap();
        if (box->finished)
            return false;
        box->finished = true;
        box->updates.push(DesktopEvent::Update(id, PortalUpdate::Finished(rstd::move(result))));
    }
    (void)changed.notifier().notify();
    (void)wake.request();
    return true;
}
auto Task::take(Vec<DesktopEvent> &events) const -> bool {
    auto box = inbox.lock().unwrap();
    for (auto &event : box->updates)
        events.push(rstd::move(event));
    box->updates.clear();
    return box->finished;
}
auto Task::close_messages() const -> Vec<dbusto::Message> {
    Vec<dbusto::Message> messages;
    auto box = inbox.lock().unwrap();
    if (!box->pending.is_empty()) {
        auto close = request_close(box->pending.as_str());
        close.destination = box->owner.clone();
        messages.push(rstd::move(close));
        box->pending = String::make();
    }
    if (!box->session.is_empty()) {
        messages.push(dbusto::method_call(box->owner.as_str(), box->session.as_str(), session_interface, "Close"_str));
        box->session = String::make();
    }
    return messages;
}
auto Context::token() -> String { return rstd::format("{}_{}", task->seed, ++counter); }
auto Context::call(dbusto::Message message) -> async::coro<Result<dbusto::Message, Error>> {
    {
        auto box = task->inbox.lock().unwrap();
        if (box->finished)
            co_return Err(Error::Cancelled);
        if (box->overflow)
            co_return Err(Error::Busy);
        if (!box->owner.is_empty())
            message.destination = box->owner.clone();
    }
    auto reply = co_await connection.call(rstd::move(message));
    if (!reply)
        co_return Err(bus_error(reply.unwrap_err()));
    if (!reply->sender.as_str().starts_with(":"_str))
        co_return Err(Error::Failed);
    {
        auto box = task->inbox.lock().unwrap();
        if (box->owner.is_empty())
            box->owner = reply->sender.clone();
        if (box->owner != reply->sender)
            co_return Err(Error::Failed);
    }
    co_return Ok(rstd::move(*reply));
}
auto Context::request(dbusto::Message message) -> async::coro<Result<dbusto::PropertyMap, Error>> {
    // The portal can emit Response before the method reply tells us the request path.
    task->inbox.lock().unwrap()->expecting = true;
    auto reply = co_await call(rstd::move(message));
    if (!reply)
        co_return Err(reply.unwrap_err());
    auto handle = request_handle(*reply);
    if (!handle)
        co_return Err(handle.unwrap_err());
    task->inbox.lock().unwrap()->pending = rstd::move(*handle);
    for (;;) {
        Option<dbusto::Message> matched;
        {
            auto box = task->inbox.lock().unwrap();
            if (box->finished)
                co_return Err(Error::Cancelled);
            if (box->overflow)
                co_return Err(Error::Busy);
            for (usize i; i < box->signals.len();) {
                auto &event = box->signals[i];
                if (event.sender == box->owner && closed(event) && event.path == box->session)
                    co_return Err(Error::Cancelled);
                if (!is_response(event)) {
                    ++i;
                    continue;
                }
                if (event.sender == box->owner && event.path == box->pending) {
                    matched = Some(box->signals.remove(i));
                    box->pending = String::make();
                    box->expecting = false;
                    break;
                }
                (void)box->signals.remove(i);
            }
        }
        if (matched)
            co_return response(*matched);
        (void)co_await task->changed.notified();
    }
}
void Context::publish(PortalUpdate update) {
    {
        auto box = task->inbox.lock().unwrap();
        if (box->finished)
            return;
        if (update.is_Location())
            box->updates.retain([](const DesktopEvent &item) {
                return !item.as_Update().update.is_Location();
            });
        box->updates.push(DesktopEvent::Update(id, rstd::move(update)));
    }
    (void)task->wake.request();
}
void Context::set_session(String path) { task->inbox.lock().unwrap()->session = rstd::move(path); }
auto Context::next_signal() -> async::coro<Result<dbusto::Message, Error>> {
    for (;;) {
        {
            auto box = task->inbox.lock().unwrap();
            if (box->finished)
                co_return Err(Error::Cancelled);
            if (box->overflow)
                co_return Err(Error::Busy);
            while (!box->signals.is_empty()) {
                auto event = box->signals.remove(usize(0));
                if (event.sender == box->owner)
                    co_return Ok(rstd::move(event));
            }
        }
        (void)co_await task->changed.notified();
    }
}
auto Context::hold_request(String path) -> async::coro<DesktopResult> {
    task->inbox.lock().unwrap()->pending = rstd::move(path);
    auto signal = co_await next_signal();
    co_return signal ? DesktopResult(Ok(empty {})) : DesktopResult(Err(signal.unwrap_err()));
}
auto run(Context ctx, PortalAction options) -> async::coro<empty> {
    auto result = options.is_ScreenCast() ? co_await screen_cast(ctx, options.as_ScreenCast().options)
                  : options.is_Location() ? co_await location(ctx, options.as_Location().options)
                                          : co_await action(ctx, options);
    for (auto &message : ctx.task->close_messages()) {
        message.flags = u8(1);
        (void)co_await ctx.connection.send(rstd::move(message));
    }
    (void)ctx.task->finish(rstd::move(result));
    co_return empty {};
}
}
