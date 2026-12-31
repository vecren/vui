module vui.host;
import :desktop;
import :platform.linux.services;
import :platform.linux.portal_protocol;
import :platform.linux.notification;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host::detail {
namespace async = rstd::async;
using rstd::sync::Arc;
using dbusto::Message;
using dbusto::PropertyMap;
using dbusto::Value;

struct Registration {
    DesktopService service;
    Serial id;
    Option<TrayOptions> tray;
    Option<GlobalShortcut> shortcut;
    async::Notify changed = async::Notify::make().unwrap();
    String parent = String::make();
    async::Notify stop = async::Notify::make().unwrap();
    struct Output {
        Vec<DesktopEvent> events;
        Vec<NotificationCommand> notices;
        Option<String> configuration_parent;
        bool finished {}, bound {}, configuring {};
    };
    rstd::sync::Mutex<Output> output { Output {} };

    Registration(DesktopService service, Serial id) : service(service), id(id) {}
    void publish(const FrameWaker &wake, DesktopEvent event, bool finished = false) const {
        {
            auto guard = output.lock().unwrap();
            if (!finished && !event.is_Service() && guard->events.len() >= usize(256))
                return;
            if (event.is_Service()) {
                if (event.as_Service().service == DesktopService::Shortcut)
                    guard->bound = event.as_Service().result.is_ok();
                if (event.as_Service().service == DesktopService::ShortcutConfiguration)
                    guard->configuring = false;
            }
            guard->events.push(rstd::move(event));
            guard->finished = finished;
        }
        (void)wake.request();
    }
};
struct ServiceWorker {
    FrameWaker wake;
    async::Notify changed = async::Notify::make().unwrap();
    struct Queue {
        Vec<Arc<Registration>> pending;
        bool closed {};
    };
    rstd::sync::Mutex<Queue> queue { Queue {} };
    explicit ServiceWorker(FrameWaker wake) : wake(rstd::move(wake)) {}
};

namespace {
using Error = DesktopPortalError;
constexpr auto desktop = "org.freedesktop.portal.Desktop"_str;
constexpr auto desktop_path = "/org/freedesktop/portal/desktop"_str;
constexpr auto shortcuts = "org.freedesktop.portal.GlobalShortcuts"_str;
constexpr auto watcher = "org.kde.StatusNotifierWatcher"_str;
constexpr auto item_path = "/StatusNotifierItem"_str;
constexpr auto item_iface = "org.kde.StatusNotifierItem"_str;
constexpr auto menu_path = "/MenuBar"_str;
constexpr auto menu_iface = "com.canonical.dbusmenu"_str;

auto text(ref<str> s) -> Value { return Value::Text(String::make(s)); }
auto trigger(const GlobalShortcut &key) -> String {
    String out = String::make();
    if (key.modifiers.control)
        out.push_str("CTRL+"_str);
    if (key.modifiers.alt)
        out.push_str("ALT+"_str);
    if (key.modifiers.shift)
        out.push_str("SHIFT+"_str);
    if (key.modifiers.meta)
        out.push_str("LOGO+"_str);
    if (key.key == Key::Space)
        out.push_str("space"_str);
    else
        out.push(char('a' + int(key.key) - int(Key::A)));
    return out;
}

auto shortcut_request(const dbusto::Connection &bus, String &owner, Message call)
    -> async::coro<Result<PropertyMap, Error>> {
    auto reply = co_await bus.call(rstd::move(call));
    if (reply.is_err())
        co_return Err(portal::bus_error(reply.unwrap_err()));
    auto path = portal::request_handle(*reply);
    if (!path || !reply->sender.as_str().starts_with(":"_str) || (!owner.is_empty() && owner != reply->sender))
        co_return Err(Error::Failed);
    owner = reply->sender.clone();
    for (;;) {
        auto event = co_await bus.next();
        if (!event)
            co_return Err(portal::bus_error(event.unwrap_err()));
        if (auto change = portal::desktop_owner_change(*event); change && *change != portal::OwnerChange::Acquired)
            co_return Err(Error::Unavailable);
        if (event->sender == owner && event->path == *path && portal::is_response(*event))
            co_return portal::response(*event);
    }
}
using Binding = rstd::tuple<String, PropertyMap>;
auto configure(const dbusto::Connection &bus, const String &owner, const String &session, const String &parent)
    -> async::coro<DesktopResult> {
    auto check = portal::version_call(shortcuts);
    check.destination = owner.clone();
    auto supported = co_await bus.call(rstd::move(check));
    if (!supported)
        co_return Err(portal::bus_error(supported.unwrap_err()));
    auto version = portal::version_reply(*supported);
    if (!version)
        co_return Err(version.unwrap_err());
    if (*version < u32(2))
        co_return Err(Error::Unsupported);
    auto call = dbusto::method_call(owner.as_str(), desktop_path, shortcuts, "ConfigureShortcuts"_str, dbusto::pack(dbusto::ObjectPath { session.clone() }, parent.clone(), PropertyMap {}));
    auto response = co_await bus.call(rstd::move(call));
    if (!response)
        co_return Err(portal::bus_error(response.unwrap_err()));
    if (response->sender != owner || !response->body.is_empty())
        co_return Err(Error::Failed);
    co_return Ok(empty {});
}
auto shortcut_description(const Binding &binding) -> Option<String> {
    auto description = binding.get<1>().get("trigger_description"_Str);
    if (description && (**description).is_Text())
        return Some((**description).as_Text().value.clone());
    return None();
}
auto session_shortcuts(const dbusto::Connection &bus, String &owner, Message call)
    -> async::coro<Result<Vec<Binding>, Error>> {
    auto response = co_await shortcut_request(bus, owner, rstd::move(call));
    if (!response)
        co_return Err(response.unwrap_err());
    auto entries = response->get("shortcuts"_Str);
    if (!entries)
        co_return Err(Error::Failed);
    auto bindings = dbusto::Codec<Vec<Binding>>::decode(**entries);
    if (!bindings)
        co_return Err(Error::Failed);
    co_return Ok(rstd::move(*bindings));
}
auto bind_shortcut(const dbusto::Connection &bus, const Registration &job, const FrameWaker &wake)
    -> async::coro<DesktopResult> {
    for (auto rule : { portal::response_match(), portal::owner_change_match(), "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.GlobalShortcuts'"_str, "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Session',member='Closed'"_str }) {
        auto subscribed = co_await bus.add_match(rule);
        if (!subscribed)
            co_return Err(portal::bus_error(subscribed.unwrap_err()));
    }
    String owner = String::make();
    auto name = rstd::format("vui_{}", job.id);
    PropertyMap create;
    create.insert("session_handle_token"_Str, Value::Text(name.clone()));
    create.insert("handle_token"_Str, text("vui_create"_str));
    auto opened = co_await shortcut_request(bus, owner, dbusto::method_call(desktop, desktop_path, shortcuts, "CreateSession"_str, dbusto::pack(rstd::move(create))));
    if (!opened)
        co_return Err(opened.unwrap_err());
    auto entry = opened->get("session_handle"_Str);
    if (!entry || !(**entry).is_Text())
        co_return Err(Error::Failed);
    const auto &session = (**entry).as_Text().value;
    if (!dbusto::valid_path(session.as_str()) || !session.as_str().starts_with("/org/freedesktop/portal/desktop/session/"_str))
        co_return Err(Error::Failed);
    // ListShortcuts includes previous assignments. The new session still needs BindShortcuts.
    PropertyMap query;
    query.insert("handle_token"_Str, text("vui_list"_str));
    auto previous = co_await session_shortcuts(bus, owner, dbusto::method_call(owner.as_str(), desktop_path, shortcuts, "ListShortcuts"_str, dbusto::pack(dbusto::ObjectPath { session.clone() }, rstd::move(query))));
    if (!previous && previous.as_ref().unwrap_err() != Error::Unsupported)
        co_return Err(previous.unwrap_err());
    PropertyMap props, options;
    props.insert("description"_Str, Value::Text(job.shortcut->description.clone()));
    props.insert("preferred_trigger"_Str, Value::Text(trigger(*job.shortcut)));
    options.insert("handle_token"_Str, text("vui_bind"_str));
    Vec<Binding> bindings;
    bindings.push(Binding { name.clone(), rstd::move(props) });
    auto body = dbusto::pack(dbusto::ObjectPath { session.clone() }, rstd::move(bindings), job.parent.clone(), rstd::move(options));
    auto bound = co_await session_shortcuts(bus, owner, dbusto::method_call(owner.as_str(), desktop_path, shortcuts, "BindShortcuts"_str, rstd::move(body)));
    if (!bound)
        co_return Err(bound.unwrap_err());
    if (bound->len() != usize(1) || (*bound)[usize()].get<0>() != name)
        co_return Err(Error::Cancelled);
    job.publish(wake, DesktopEvent::Service(job.service, job.id, Ok(empty {})));
    auto description = shortcut_description((*bound)[usize()]);
    if (!description && previous)
        for (const auto &binding : *previous)
            if (binding.get<0>() == name)
                description = shortcut_description(binding);
    if (description)
        job.publish(wake, DesktopEvent::ShortcutBinding(job.id, rstd::move(*description)));
    for (;;) {
        auto ready = co_await async::select(job.changed.notified(), async::into_future(bus.next()));
        if (ready.is_left()) {
            auto parent = job.output.lock().unwrap()->configuration_parent.take();
            if (!parent)
                continue;
            auto configured = co_await configure(bus, owner, session, *parent);
            job.publish(wake, DesktopEvent::Service(DesktopService::ShortcutConfiguration, job.id, rstd::move(configured)));
            continue;
        }
        auto event = rstd::move(ready).unwrap_right();
        if (!event || portal::desktop_owner_change(*event))
            co_return Err(Error::Unavailable);
        if (event->type != dbusto::MessageType::Signal || event->sender != owner)
            continue;
        if (event->path == session && event->interface.as_str() == "org.freedesktop.portal.Session"_str &&
            event->member.as_str() == "Closed"_str)
            co_return Err(Error::Cancelled);
        if (event->path.as_str() != desktop_path || event->interface.as_str() != shortcuts)
            continue;
        if (event->member.as_str() == "ShortcutsChanged"_str) {
            auto changed = dbusto::unpack<dbusto::ObjectPath, Vec<Binding>>(event->body);
            if (changed && changed->get<0>().text == session) {
                bool present {};
                for (const auto &binding : changed->get<1>())
                    if (binding.get<0>() == name) {
                        if (auto updated = shortcut_description(binding))
                            job.publish(wake, DesktopEvent::ShortcutBinding(job.id, rstd::move(*updated)));
                        present = true;
                    }
                if (!present)
                    co_return Err(Error::Cancelled);
            }
        }
        const bool released = event->member.as_str() == "Deactivated"_str;
        if (!released && event->member.as_str() != "Activated"_str)
            continue;
        auto data = dbusto::unpack<dbusto::ObjectPath, String, u64, PropertyMap>(event->body);
        if (data && data->get<0>().text == session && data->get<1>() == name)
            job.publish(wake, released ? DesktopEvent::ShortcutReleased(job.id) : DesktopEvent::Shortcut(job.id));
    }
}

auto menu_fields(const NativeMenuItem *item) -> PropertyMap {
    PropertyMap fields;
    if (!item)
        fields.insert("children-display"_Str, text("submenu"_str));
    else if (!item->id)
        fields.insert("type"_Str, text("separator"_str));
    else {
        String label = String::make();
        auto chars = item->label.as_str().chars();
        for (auto c = chars.next(); c; c = chars.next()) {
            if (c->to_primitive() == '_')
                label.push('_');
            label.push(*c);
        }
        fields.insert("label"_Str, Value::Text(rstd::move(label)));
        fields.insert("enabled"_Str, Value::Boolean(item->enabled));
        if (item->checked) {
            fields.insert("toggle-type"_Str, text("checkmark"_str));
            fields.insert("toggle-state"_Str, Value::Int32(i32(1)));
        }
    }
    return fields;
}
auto properties(const TrayOptions &tray, bool item) -> PropertyMap {
    PropertyMap fields;
    if (item) {
        fields.insert("Category"_Str, text("ApplicationStatus"_str));
        fields.insert("Id"_Str, Value::Text(tray.title.clone()));
        fields.insert("Title"_Str, Value::Text(tray.title.clone()));
        fields.insert("Status"_Str, text("Active"_str));
        fields.insert("IconName"_Str, text(tray.icon_name.is_empty() ? "application-x-executable"_str : tray.icon_name.as_str()));
        fields.insert("ItemIsMenu"_Str, Value::Boolean(false));
        fields.insert("Menu"_Str, Value::Path(String::make(tray.menu.items.is_empty() ? "/"_str : menu_path)));
    } else {
        fields.insert("Version"_Str, Value::UInt32(u32(3)));
        fields.insert("TextDirection"_Str, text("ltr"_str));
        fields.insert("Status"_Str, text("normal"_str));
        fields.insert("IconThemePath"_Str, dbusto::Codec<Vec<String>>::encode({}));
    }
    return fields;
}
using Layout = rstd::tuple<i32, PropertyMap, Vec<Value>>;
auto tray_reply(const Message &call, const Registration &job, const FrameWaker &wake) -> Message {
    const auto &tray = *job.tray;
    const auto &items = tray.menu.items;
    const auto path = call.path.as_str(), iface = call.interface.as_str(), method = call.member.as_str();
    const bool item = path == item_path;
    auto unsupported = [&] {
        return dbusto::method_error(call, "org.freedesktop.DBus.Error.UnknownMethod"_str, "Unknown method"_str);
    };
    auto invalid = [&] {
        return dbusto::method_error(call, "org.freedesktop.DBus.Error.InvalidArgs"_str, "Invalid arguments"_str);
    };
    if (!item && path != menu_path)
        return unsupported();
    if (iface == "org.freedesktop.DBus.Properties"_str) {
        auto fields = properties(tray, item);
        const auto expected = item ? item_iface : menu_iface;
        if (method == "GetAll"_str) {
            auto args = dbusto::unpack<String>(call.body);
            if (args && args->get<0>().as_str() == expected)
                return dbusto::method_return(call, dbusto::pack(rstd::move(fields)));
        } else if (method == "Get"_str) {
            auto args = dbusto::unpack<String, String>(call.body);
            if (args && args->get<0>().as_str() == expected)
                if (auto value = fields.get(args->get<1>()))
                    return dbusto::method_return(call, dbusto::pack((**value).clone()));
        }
        return invalid();
    }
    if (item && iface == item_iface && method == "Activate"_str) {
        if (!dbusto::unpack<i32, i32>(call.body))
            return invalid();
        job.publish(wake, DesktopEvent::TrayAction(0));
        return dbusto::method_return(call);
    }
    if (item || iface != menu_iface)
        return unsupported();
    auto entry = [&](i32 id) -> const NativeMenuItem * {
        return id > i32() && usize(id.to_primitive()) <= items.len() ? &items[usize(id.to_primitive() - 1)] : nullptr;
    };
    if (method == "GetLayout"_str) {
        auto args = dbusto::unpack<i32, i32, Vec<String>>(call.body);
        if (!args)
            return invalid();
        const auto parent = args->get<0>();
        if (parent != i32() && !entry(parent))
            return invalid();
        Vec<Value> children;
        if (parent == i32() && args->get<1>() != i32()) {
            int index = 0;
            for (const auto &child : items)
                children.push(dbusto::Codec<Layout>::encode(Layout { i32(++index), menu_fields(&child), Vec<Value> {} }));
        }
        return dbusto::method_return(call, dbusto::pack(u32(1), Layout { parent, menu_fields(entry(parent)), rstd::move(children) }));
    }
    if (method == "AboutToShow"_str)
        return dbusto::method_return(call, dbusto::pack(false));
    if (method == "AboutToShowGroup"_str) {
        auto args = dbusto::unpack<Vec<i32>>(call.body);
        if (!args)
            return invalid();
        Vec<i32> failures;
        for (auto id : args->get<0>())
            if (id != i32() && !entry(id))
                failures.push(i32(id));
        return dbusto::method_return(call, dbusto::pack(Vec<i32> {}, rstd::move(failures)));
    }
    if (method == "GetProperty"_str) {
        auto args = dbusto::unpack<i32, String>(call.body);
        if (!args || (args->get<0>() != i32() && !entry(args->get<0>())))
            return invalid();
        auto fields = menu_fields(entry(args->get<0>()));
        if (auto value = fields.get(args->get<1>()))
            return dbusto::method_return(call, dbusto::pack((**value).clone()));
        return invalid();
    }
    if (method == "GetGroupProperties"_str) {
        auto args = dbusto::unpack<Vec<i32>, Vec<String>>(call.body);
        if (!args)
            return invalid();
        using Group = rstd::tuple<i32, PropertyMap>;
        Vec<Group> result;
        auto &ids = args->get<0>();
        if (ids.is_empty())
            for (int i = 0; usize(i) <= items.len(); ++i)
                ids.push(i32(i));
        if (ids.len() > usize(257))
            return invalid();
        for (auto id : ids)
            if (id == i32() || entry(id))
                result.push(Group { id, menu_fields(entry(id)) });
        return dbusto::method_return(call, dbusto::pack(rstd::move(result)));
    }
    using Event = rstd::tuple<i32, String, Value, u32>;
    auto deliver = [&](const Event &event) {
        if (event.get<1>().as_str() != "clicked"_str)
            return true;
        const auto *clicked = entry(event.get<0>());
        if (!clicked || !clicked->enabled || !clicked->id)
            return false;
        job.publish(wake, DesktopEvent::TrayAction(clicked->id));
        return true;
    };
    if (method == "Event"_str) {
        auto args = dbusto::unpack<i32, String, Value, u32>(call.body);
        if (!args || !deliver(*args))
            return invalid();
        return dbusto::method_return(call);
    }
    if (method == "EventGroup"_str) {
        auto args = dbusto::unpack<Vec<Event>>(call.body);
        if (!args || args->get<0>().len() > usize(256))
            return invalid();
        Vec<i32> failures;
        for (const auto &event : args->get<0>())
            if (!deliver(event))
                failures.push(i32(event.get<0>()));
        return dbusto::method_return(call, dbusto::pack(rstd::move(failures)));
    }
    return unsupported();
}
auto serve_tray(const dbusto::Connection &bus, const Registration &job, const FrameWaker &wake)
    -> async::coro<DesktopResult> {
    auto rule = co_await bus.add_match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'"_str);
    if (!rule)
        co_return Err(portal::bus_error(rule.unwrap_err()));
    auto registered = co_await bus.call(dbusto::method_call(watcher, "/StatusNotifierWatcher"_str, watcher, "RegisterStatusNotifierItem"_str, dbusto::pack(String::make(item_path))));
    if (!registered)
        co_return Err(portal::bus_error(registered.unwrap_err()));
    job.publish(wake, DesktopEvent::Service(job.service, job.id, Ok(empty {})));
    for (;;) {
        auto call = co_await bus.next();
        if (!call)
            co_return Err(Error::Unavailable);
        if (call->type == dbusto::MessageType::Signal && call->sender.as_str() == "org.freedesktop.DBus"_str &&
            call->member.as_str() == "NameOwnerChanged"_str) {
            auto data = dbusto::unpack<String, String, String>(call->body);
            if (data && data->get<0>().as_str() == watcher && data->get<1>() == registered->sender)
                co_return Err(Error::Unavailable);
        }
        if (call->type != dbusto::MessageType::MethodCall)
            continue;
        auto reply = tray_reply(*call, job, wake);
        if (call->expects_reply() && !(co_await bus.send(rstd::move(reply))))
            co_return Err(Error::Unavailable);
    }
}

auto serve_notifications(const dbusto::Connection &bus, const Registration &job, const FrameWaker &wake)
    -> async::coro<DesktopResult> {
    for (auto rule : { portal::owner_change_match(), "type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Notification',member='ActionInvoked',path='/org/freedesktop/portal/desktop'"_str }) {
        auto subscribed = co_await bus.add_match(rule);
        if (!subscribed)
            co_return Err(portal::bus_error(subscribed.unwrap_err()));
    }
    LinuxNotifications notifications;
    for (;;) {
        Vec<NotificationCommand> batch;
        {
            auto output = job.output.lock().unwrap();
            batch = rstd::exchange(output->notices, Vec<NotificationCommand> {});
        }
        for (auto &command : batch) {
            auto result = co_await notifications.send(bus, command);
            job.publish(wake, DesktopEvent::Service(command.service(), command.id, rstd::move(result)));
        }
        auto ready = co_await async::select(job.changed.notified(), async::into_future(bus.next()));
        if (ready.is_left())
            continue;
        auto event = rstd::move(ready).unwrap_right();
        auto change = event ? portal::desktop_owner_change(*event) : None<portal::OwnerChange>();
        if (!event || (change && *change != portal::OwnerChange::Acquired)) {
            auto output = job.output.lock().unwrap();
            notifications.disconnect(output->events, Error::Unavailable);
            co_return Err(Error::Unavailable);
        }
        if (auto action = notifications.receive(*event))
            job.publish(wake, rstd::move(*action));
    }
}

auto run_service(const Registration &job, const FrameWaker &wake) -> async::coro<DesktopResult> {
    auto address = rstd::env::var("DBUS_SESSION_BUS_ADDRESS"_str);
    if (!address || address->is_empty())
        co_return Err(Error::Unavailable);
    // Each persistent registration owns its bus identity. Disconnecting revokes its portal session or item.
    auto bus = co_await dbusto::connect(address->as_str(), { .negotiate_unix_fd = job.service == DesktopService::Notification });
    if (!bus)
        co_return Err(portal::bus_error(bus.unwrap_err()));
    auto driver = async::AbortOnDropHandle(async::spawn(rstd::move(bus->driver).run()));
    if (job.tray)
        co_return co_await serve_tray(bus->connection, job, wake);
    if (job.shortcut)
        co_return co_await bind_shortcut(bus->connection, job, wake);
    co_return co_await serve_notifications(bus->connection, job, wake);
}
auto dispatch_service(Arc<Registration> job, FrameWaker wake) -> async::coro<empty> {
    auto done = co_await async::select(job->stop.notified(), async::into_future(run_service(*job, wake)));
    if (done.is_left())
        co_return empty {};
    auto result = rstd::move(done).unwrap_right();
    if (job->service == DesktopService::Notification) {
        auto error = result.is_err() ? result.unwrap_err() : Error::Unavailable;
        {
            auto output = job->output.lock().unwrap();
            output->finished = true;
            for (const auto &pending : output->notices)
                output->events.push(DesktopEvent::Service(pending.service(), pending.id, Err(error)));
            output->notices.clear();
        }
        (void)wake.request();
    } else {
        job->publish(wake, DesktopEvent::Service(job->service, job->id, rstd::move(result)), true);
    }
    co_return empty {};
}
auto service_worker(Arc<ServiceWorker> worker) -> async::coro<empty> {
    for (;;) {
        (void)co_await worker->changed.notified();
        Vec<Arc<Registration>> pending;
        {
            auto queue = worker->queue.lock().unwrap();
            if (queue->closed)
                break;
            pending = rstd::exchange(queue->pending, Vec<Arc<Registration>> {});
        }
        for (auto &job : pending)
            (void)async::spawn(dispatch_service(rstd::move(job), worker->wake));
    }
    co_return empty {};
}
} // namespace
LinuxServices::LinuxServices(FrameWaker wake) : worker_(Arc<ServiceWorker>::make(rstd::move(wake))) {
    auto worker = rstd::thread::spawn([state = worker_.clone()]() mutable {
        (void)async::block_on(service_worker(rstd::move(state)));
    });
    if (!worker)
        worker_->queue.lock().unwrap()->closed = true;
}
LinuxServices::~LinuxServices() {
    worker_->queue.lock().unwrap()->closed = true;
    (void)worker_->changed.notifier().notify();
}
auto LinuxServices::start(Arc<Registration> job) -> DesktopResult {
    for (auto &existing : active_) {
        if (existing->service == job->service && existing->id == job->id && job->service != DesktopService::Tray)
            return Err(Error::Busy);
        if (existing->shortcut && job->shortcut && existing->shortcut->key == job->shortcut->key &&
            existing->shortcut->modifiers == job->shortcut->modifiers)
            return Err(Error::Busy);
    }
    {
        auto queue = worker_->queue.lock().unwrap();
        if (queue->closed)
            return Err(Error::Unavailable);
        if (queue->pending.len() >= usize(64) || active_.len() >= usize(64))
            return Err(Error::Busy);
        if (job->tray)
            (void)remove(DesktopService::Tray, 0);
        queue->pending.push(job.clone());
        active_.push(rstd::move(job));
    }
    (void)worker_->changed.notifier().notify();
    return Ok(empty {});
}
auto LinuxServices::tray(TrayOptions options) -> DesktopResult {
    auto job = Arc<Registration>::make(DesktopService::Tray, 0);
    job.get_mut().unwrap()->tray = Some(rstd::move(options));
    return start(rstd::move(job));
}
auto LinuxServices::shortcut(Serial id, GlobalShortcut shortcut, String parent) -> DesktopResult {
    auto job = Arc<Registration>::make(DesktopService::Shortcut, id);
    job.get_mut().unwrap()->shortcut = Some(rstd::move(shortcut));
    job.get_mut().unwrap()->parent = rstd::move(parent);
    return start(rstd::move(job));
}
auto LinuxServices::configure_shortcut(Serial id, String parent) -> DesktopResult {
    for (auto &job : active_) {
        if (job->service != DesktopService::Shortcut || job->id != id)
            continue;
        {
            auto output = job->output.lock().unwrap();
            if (!output->bound || output->configuring)
                return Err(Error::Busy);
            output->configuration_parent = Some(rstd::move(parent));
            output->configuring = true;
        }
        (void)job->changed.notifier().notify();
        return Ok(empty {});
    }
    return Err(Error::InvalidArgument);
}
auto LinuxServices::queue_notification(Serial id, Option<DesktopNotification> notification) -> DesktopResult {
    // One connection owns Add, Remove and ActionInvoked for this service owner. Keep updates in issue order.
    for (auto &job : active_) {
        if (job->service != DesktopService::Notification)
            continue;
        {
            auto output = job->output.lock().unwrap();
            if (output->finished)
                return Err(Error::Unavailable);
            if (output->notices.len() + output->events.len() >= usize(64))
                return Err(Error::Busy);
            output->notices.push({ id, rstd::move(notification) });
        }
        (void)job->changed.notifier().notify();
        return Ok(empty {});
    }
    auto job = Arc<Registration>::make(DesktopService::Notification, 0);
    job->output.lock().unwrap()->notices.push({ id, rstd::move(notification) });
    return start(rstd::move(job));
}
auto LinuxServices::notify(Serial id, DesktopNotification notification) -> DesktopResult {
    auto valid = LinuxNotifications::validate(notification);
    if (!valid)
        return valid;
    return queue_notification(id, Some(rstd::move(notification)));
}
auto LinuxServices::remove_notification(Serial id) -> DesktopResult {
    return queue_notification(id, None());
}
auto LinuxServices::remove(DesktopService service, Serial id) -> DesktopResult {
    for (usize i; i < active_.len(); ++i)
        if (active_[i]->service == service && active_[i]->id == id) {
            auto job = active_.remove(i);
            (void)job->stop.notifier().notify();
            return Ok(empty {});
        }
    if (service == DesktopService::Tray)
        return Ok(empty {});
    return Err(Error::InvalidArgument);
}
void LinuxServices::take_events(Vec<DesktopEvent> &out) {
    for (usize i; i < active_.len();) {
        bool finished {};
        {
            auto output = active_[i]->output.lock().unwrap();
            for (auto &event : output->events)
                out.push(rstd::move(event));
            output->events.clear();
            finished = output->finished;
        }
        if (finished)
            (void)active_.remove(i);
        else
            ++i;
    }
}
} // namespace vui::host::detail
