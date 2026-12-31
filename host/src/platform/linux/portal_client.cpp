module vui.host;
import :desktop;
import :platform.linux.portal_client;
import :platform.linux.portal_task;
import :platform.linux.portal_protocol;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui::host {
auto desktop_sandbox() -> DesktopSandbox {
    if (rstd::env::var_os("FLATPAK_ID"_str))
        return DesktopSandbox::Flatpak;
    if (rstd::env::var_os("SNAP"_str))
        return DesktopSandbox::Snap;
    const auto path = rstd::path::PathBuf::from("/.flatpak-info"_str);
    auto marker = rstd::fs::exists(path.as_path());
    if (!marker)
        return DesktopSandbox::Unknown;
    return *marker ? DesktopSandbox::Flatpak : DesktopSandbox::NoneDetected;
}
}

namespace vui::host::detail {
namespace async = rstd::async;
using rstd::sync::Arc;

namespace {
constexpr usize max_requests { 64 };
enum class RequestKind { Files,
                         Uri };
enum class AppearanceWatch { Off,
                             Waiting,
                             Requested,
                             Reading,
                             Watching };

struct PortalCall {
    dbusto::Message message;
    unsigned minimum_version {};
    Option<OpenPath> local;
    String parent = String::make();
    String external = String::make();
};

struct PortalRequest {
    Serial id;
    RequestKind kind;
    String token;
    Option<PortalCall> call;
    String predicted = String::make();
    String handle = String::make();
    String sender = String::make();
    bool cancelled {};
};
struct Operation {
    Arc<portal::Task> task;
    String parent;
    Option<PortalAction> action;
};
struct PortalCommands {
    Vec<Operation> operations;
    bool closed {}, failed {};
    AppearanceWatch watch { AppearanceWatch::Off };
    Serial watch_generation {};
    String appearance_sender = String::make();
    Option<DesktopAppearance> appearance;
    Vec<dbusto::Message> early_appearance;
    Vec<dbusto::Message> early_responses;
    Vec<PortalRequest> requests;
    Vec<String> close_paths;
    Vec<DesktopEvent> events;
    auto contains(Serial id) const -> bool {
        for (const auto &op : operations)
            if (op.task->id == id)
                return true;
        for (const auto &request : requests)
            if (request.id == id)
                return true;
        for (const auto &event : events)
            if (event.request_id() == id)
                return true;
        return false;
    }
};

auto request_error(const PortalRequest &request, DesktopPortalError error) -> DesktopEvent {
    if (request.kind == RequestKind::Files)
        return DesktopEvent::Files(request.id, Err(error));
    return DesktopEvent::Uri(request.id, Err(error));
}

auto request_result(const PortalRequest &request, const dbusto::Message &message) -> DesktopEvent {
    if (request.kind == RequestKind::Files)
        return DesktopEvent::Files(request.id, portal::file_chooser_result(message));
    return DesktopEvent::Uri(request.id, portal::open_uri_result(message));
}

auto secure_token() -> Result<String, DesktopPortalError> {
    array<u8, 16> bytes {};
    if (rstd::random::fill_secure(bytes.as_mut_slice()).is_err())
        return Err(DesktopPortalError::Failed);
    auto token = String::make("vui_"_str);
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : bytes.as_slice()) {
        const auto value = byte.to_primitive();
        token.push(hex[value >> 4]);
        token.push(hex[value & 15]);
    }
    return Ok(rstd::move(token));
}

void publish_appearance(PortalCommands &fields, DesktopAppearanceResult value) {
    for (usize i {}; i < fields.events.len(); ++i)
        if (fields.events[i].is_Appearance()) {
            fields.events[i] = DesktopEvent::Appearance(rstd::move(value));
            return;
        }
    fields.events.push(DesktopEvent::Appearance(rstd::move(value)));
}
} // namespace

struct PortalClientState {
    FrameWaker wake;
    async::Notify changed = async::Notify::make().unwrap();
    async::Notify stop = async::Notify::make().unwrap();
    rstd::sync::Mutex<PortalCommands> fields { PortalCommands {} };

    explicit PortalClientState(FrameWaker value) : wake(rstd::move(value)) {}

    auto enqueue(Serial id, RequestKind kind, String token, PortalCall call) const
        -> Result<empty, DesktopPortalError> {
        {
            auto locked = fields.lock().unwrap();
            if (locked->failed || locked->closed)
                return Err(DesktopPortalError::Unavailable);
            if (!id)
                return Err(DesktopPortalError::InvalidArgument);
            if (locked->operations.len() + locked->requests.len() + locked->events.len() >= max_requests || locked->contains(id))
                return Err(DesktopPortalError::Busy);
            locked->requests.push({ id, kind, rstd::move(token), Some(rstd::move(call)) });
        }
        (void)changed.notifier().notify();
        return Ok(empty {});
    }

    void disconnected(DesktopPortalError error, bool keep_watch = false) const {
        bool report {};
        {
            auto locked = fields.lock().unwrap();
            if (!locked->closed) {
                for (const auto &request : locked->requests)
                    if (!request.cancelled) {
                        locked->events.push(request_error(request, error));
                        report = true;
                    }
                if (locked->watch != AppearanceWatch::Off) {
                    publish_appearance(*locked, Err(error));
                    report = true;
                }
            }
            for (auto &op : locked->operations) {
                op.action = None();
                (void)op.task->finish(Err(error));
            }
            locked->requests.clear();
            locked->close_paths.clear();
            locked->early_appearance.clear();
            locked->early_responses.clear();
            locked->appearance = None();
            locked->appearance_sender = String::make();
            locked->watch = keep_watch && locked->watch != AppearanceWatch::Off
                                ? AppearanceWatch::Waiting
                                : AppearanceWatch::Off;
            ++locked->watch_generation;
        }
        if (report)
            (void)wake.request();
    }
};

namespace {
auto close_request(dbusto::Connection connection, String path) -> async::coro<empty> {
    auto message = portal::request_close(path.as_str());
    message.flags = u8(1);
    (void)co_await connection.send(rstd::move(message));
    co_return empty {};
}

auto take_shutdown_paths(const Arc<PortalClientState> &state) -> Vec<String> {
    auto locked = state->fields.lock().unwrap();
    auto paths = rstd::exchange(locked->close_paths, Vec<String> {});
    for (const auto &request : locked->requests)
        if (!request.handle.is_empty())
            paths.push(request.handle.clone());
        else if (!request.predicted.is_empty())
            paths.push(request.predicted.clone());
    return paths;
}

auto close_requests(dbusto::Connection connection, Vec<String> paths) -> async::coro<empty> {
    for (auto &path : paths)
        (void)co_await close_request(connection.clone(), rstd::move(path));
    co_return empty {};
}

void finish_request(const Arc<PortalClientState> &state, ref<str> token, OpenUriResult result) {
    bool report {};
    {
        auto locked = state->fields.lock().unwrap();
        for (usize i {}; i < locked->requests.len(); ++i)
            if (locked->requests[i].token.as_str() == token) {
                auto request = locked->requests.remove(i);
                if (!request.cancelled && !locked->closed) {
                    if (result.is_err())
                        locked->events.push(request_error(request, result.unwrap_err()));
                    else
                        locked->events.push(DesktopEvent::Uri(request.id, Ok(empty {})));
                    report = true;
                }
                break;
            }
    }
    if (report)
        (void)state->wake.request();
}

auto active(const Arc<PortalClientState> &state, ref<str> token) -> bool {
    auto locked = state->fields.lock().unwrap();
    for (const auto &request : locked->requests)
        if (request.token.as_str() == token)
            return !locked->closed && !request.cancelled;
    return false;
}

auto open_target(const OpenPath &target) -> Result<rstd::os::fd::OwnedFd, DesktopPortalError> {
    auto file = rstd::fs::OpenOptions::make().read(true).nonblock(true).open(target.path.as_path());
    if (!file)
        return Err(DesktopPortalError::Failed);
    auto info = file->metadata();
    if (!info)
        return Err(DesktopPortalError::Failed);
    if ((!info->is_file() && !info->is_dir()) ||
        (target.action == DesktopPathAction::Folder && !info->is_dir()) ||
        (target.action == DesktopPathAction::File && !info->is_file()))
        return Err(DesktopPortalError::InvalidArgument);
    return Ok(rstd::move(*file).into_owned_fd());
}

auto fallback(const Arc<PortalClientState> &state, ref<str> token, Option<dbusto::Connection> connection,
              PortalCall call) -> async::coro<OpenUriResult> {
    if (call.local && call.local->action != DesktopPathAction::File) {
        if (connection) {
            auto reply = co_await connection->call(portal::file_manager_call(call.local->path.as_path(), call.local->action));
            if (reply)
                co_return Ok(empty {});
            const auto error = portal::bus_error(reply.unwrap_err());
            if (call.local->action == DesktopPathAction::Reveal || !reply.unwrap_err().is_Remote() ||
                (error != DesktopPortalError::Unsupported && error != DesktopPortalError::Unavailable))
                co_return Err(error);
        } else if (call.local->action == DesktopPathAction::Reveal)
            co_return Err(DesktopPortalError::Unavailable);
    }
    auto opened = async::spawn_blocking([state = state.clone(), token = String::make(token), call = rstd::move(call)] {
        if (!active(state, token.as_str()))
            return false;
        auto command = rstd::process::Command::make("xdg-open"_str);
        if (call.local)
            command.arg(call.local->path.as_path().as_os_str());
        else
            command.arg(call.external.as_str());
        command.set_stdin(rstd::process::Stdio::null())
            .set_stdout(rstd::process::Stdio::null())
            .set_stderr(rstd::process::Stdio::null());
        const auto status = command.status();
        return status && status->success();
    });
    if (opened) {
        auto status = co_await rstd::move(opened).unwrap();
        if (status && *status)
            co_return Ok(empty {});
    }
    co_return Err(DesktopPortalError::Failed);
}

auto issue_request(Arc<PortalClientState> state, Option<dbusto::Connection> connection, String token, PortalCall call)
    -> async::coro<empty> {
    if (call.local) {
        auto work = async::spawn_blocking([target = OpenPath { call.local->action,
                                                               rstd::path::PathBuf::from(call.local->path.as_path()) }] {
            return open_target(target);
        });
        if (!work) {
            finish_request(state, token.as_str(), Err(DesktopPortalError::Failed));
            co_return empty {};
        }
        auto opened = co_await rstd::move(work).unwrap();
        if (!opened || !*opened) {
            finish_request(state, token.as_str(), Err(opened ? opened->unwrap_err() : DesktopPortalError::Failed));
            co_return empty {};
        }
        call.message = portal::open_path_call(rstd::move(call.parent), token.as_str(), call.local->action, rstd::move(*opened).unwrap());
    }

    Option<DesktopPortalError> error;
    if (!connection)
        error = Some(DesktopPortalError::Unavailable);
    else if (call.local && !connection->supports_unix_fd())
        error = Some(DesktopPortalError::Unsupported);
    else if (call.minimum_version) {
        auto reply = co_await connection->call(portal::version_call(call.message.interface.as_str()));
        auto version = reply.is_ok() ? portal::version_reply(*reply)
                                     : Result<u32, DesktopPortalError>(Err(portal::bus_error(reply.unwrap_err())));
        if (!version)
            error = Some(version.unwrap_err());
        else if (*version < u32(call.minimum_version))
            error = Some(DesktopPortalError::Unsupported);
    }
    if (!active(state, token.as_str())) {
        finish_request(state, token.as_str(), Err(DesktopPortalError::Cancelled));
        co_return empty {};
    }
    Option<dbusto::Message> reply;
    if (!error) {
        auto sent = co_await connection->call(rstd::move(call.message));
        if (sent)
            reply = Some(rstd::move(sent).unwrap());
        else {
            auto failure = sent.unwrap_err();
            // A lost connection after sending is ambiguous. Never launch twice.
            if (!failure.is_Remote() && !failure.is_Unsupported()) {
                finish_request(state, token.as_str(), Err(portal::bus_error(failure)));
                co_return empty {};
            }
            error = Some(portal::bus_error(failure));
        }
    }
    if (error) {
        if ((*error == DesktopPortalError::Unsupported || *error == DesktopPortalError::Unavailable) &&
            (call.local || !call.external.is_empty()) && desktop_sandbox() == DesktopSandbox::NoneDetected && active(state, token.as_str())) {
            auto result = co_await fallback(state, token.as_str(), rstd::move(connection), rstd::move(call));
            finish_request(state, token.as_str(), rstd::move(result));
        } else
            finish_request(state, token.as_str(), Err(*error));
        co_return empty {};
    }
    auto handle = portal::request_handle(*reply);
    if (handle.is_err() || !reply->sender.as_str().starts_with(":"_str)) {
        finish_request(state, token.as_str(), Err(DesktopPortalError::Failed));
        co_return empty {};
    }
    bool report {}, close_queued {};
    Option<String> close;
    {
        auto locked = state->fields.lock().unwrap();
        for (usize i {}; i < locked->requests.len(); ++i) {
            auto &request = locked->requests[i];
            if (request.token != token)
                continue;
            if (locked->closed || request.cancelled) {
                if (locked->closed)
                    close = Some(rstd::move(handle).unwrap());
                else {
                    locked->close_paths.push(rstd::move(handle).unwrap());
                    close_queued = true;
                }
                locked->requests.remove(i);
                break;
            }
            request.handle = rstd::move(handle).unwrap();
            request.sender = rstd::move(reply->sender);
            // Response can arrive before the method return that identifies its sender and path.
            for (usize j {}; j < locked->early_responses.len(); ++j) {
                const auto &pending = locked->early_responses[j];
                if (pending.path == request.handle && pending.sender == request.sender) {
                    auto message = locked->early_responses.remove(j);
                    locked->events.push(request_result(request, message));
                    locked->requests.remove(i);
                    report = true;
                    break;
                }
            }
            break;
        }
    }
    if (report)
        (void)state->wake.request();
    if (close_queued)
        (void)state->changed.notifier().notify();
    if (close)
        (void)co_await close_request(rstd::move(*connection), rstd::move(*close));
    co_return empty {};
}

auto read_appearance(Arc<PortalClientState> state, dbusto::Connection connection, Serial generation) -> async::coro<empty> {
    auto reply = co_await connection.call(portal::appearance_call());
    auto result = reply.is_ok() ? portal::appearance_reply(*reply)
                                : DesktopAppearanceResult(Err(portal::bus_error(reply.unwrap_err())));
    {
        auto locked = state->fields.lock().unwrap();
        if (locked->closed || locked->watch_generation != generation)
            co_return empty {};
        locked->watch = result.is_ok() ? AppearanceWatch::Watching : AppearanceWatch::Waiting;
        if (result.is_ok()) {
            locked->appearance_sender = reply->sender.clone();
            auto serial = reply->serial.to_primitive();
            for (const auto &queued : locked->early_appearance) {
                const auto delta = queued.serial.to_primitive() - serial;
                if (queued.sender == locked->appearance_sender && delta && delta < 0x80000000u) {
                    serial = queued.serial.to_primitive();
                    result = Ok(portal::appearance_changed(queued, *result).unwrap());
                }
            }
            locked->appearance = Some(*result);
        }
        locked->early_appearance.clear();
        publish_appearance(*locked, rstd::move(result));
    }
    (void)state->wake.request();
    co_return empty {};
}

void dispatch_signal(const Arc<PortalClientState> &state, dbusto::Message message) {
    bool report {};
    {
        auto locked = state->fields.lock().unwrap();
        if (locked->closed)
            return;
        for (auto &op : locked->operations)
            op.task->receive(message);
        if (auto scheme = portal::appearance_changed(message, locked->appearance ? *locked->appearance : DesktopAppearance {})) {
            if (locked->watch == AppearanceWatch::Reading && locked->early_appearance.len() < max_requests)
                locked->early_appearance.push(rstd::move(message));
            else if (locked->watch == AppearanceWatch::Watching && message.sender == locked->appearance_sender &&
                     locked->appearance != scheme) {
                locked->appearance = scheme;
                publish_appearance(*locked, Ok(*scheme));
                report = true;
            }
        } else if (portal::is_response(message)) {
            bool awaiting_reply {};
            for (usize i {}; i < locked->requests.len(); ++i) {
                const auto &request = locked->requests[i];
                if (request.handle == message.path && request.sender == message.sender) {
                    if (!request.cancelled) {
                        locked->events.push(request_result(request, message));
                        locked->requests.remove(i);
                        report = true;
                    }
                    awaiting_reply = false;
                    break;
                }
                awaiting_reply |= !request.predicted.is_empty() && request.handle.is_empty();
            }
            if (awaiting_reply && locked->early_responses.len() < max_requests)
                locked->early_responses.push(rstd::move(message));
        }
    }
    if (report)
        (void)state->wake.request();
}

auto start_requests(const Arc<PortalClientState> &state, const dbusto::Connection &connection) -> Vec<String> {
    auto locked = state->fields.lock().unwrap();
    if (locked->closed)
        return {};
    if (locked->watch == AppearanceWatch::Requested) {
        locked->watch = AppearanceWatch::Reading;
        (void)async::spawn(read_appearance(state.clone(), connection.clone(), ++locked->watch_generation));
    }
    for (auto &op : locked->operations) {
        if (!op.action)
            continue;
        auto action = op.action.take().unwrap();
        if (op.task->inbox.lock().unwrap()->finished)
            continue;
        portal::Context ctx { rstd::move(op.parent), op.task->id, connection.clone(), op.task.clone() };
        (void)async::spawn(portal::run(rstd::move(ctx), rstd::move(action)));
    }
    const auto unique = connection.unique_name();
    bool awaiting_reply {};
    for (const auto &request : locked->requests)
        awaiting_reply |= !request.predicted.is_empty() && request.handle.is_empty();
    if (!awaiting_reply)
        locked->early_responses.clear();
    for (usize i {}; i < locked->requests.len();) {
        auto &request = locked->requests[i];
        if (request.cancelled && (request.call || !request.handle.is_empty())) {
            auto removed = locked->requests.remove(i);
            if (!removed.handle.is_empty())
                locked->close_paths.push(rstd::move(removed.handle));
            continue;
        }
        if (request.call) {
            request.predicted = portal::request_path(unique.as_str(), request.token.as_str());
            (void)async::spawn(issue_request(state.clone(), Some(connection.clone()), request.token.clone(), request.call.take().unwrap()));
        }
        ++i;
    }
    return rstd::exchange(locked->close_paths, Vec<String> {});
}

auto subscribe(const dbusto::Connection &connection) -> async::coro<dbusto::Result<empty>> {
    auto settings = co_await connection.add_match(portal::appearance_match());
    if (settings.is_err())
        co_return settings;
    auto responses = co_await connection.add_match(portal::response_match());
    if (responses.is_err())
        co_return responses;
    auto sessions = co_await connection.add_match("type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Session',member='Closed'"_str);
    if (!sessions)
        co_return sessions;
    auto locations = co_await connection.add_match("type='signal',sender='org.freedesktop.portal.Desktop',interface='org.freedesktop.portal.Location',member='LocationUpdated'"_str);
    if (!locations)
        co_return locations;
    co_return co_await connection.add_match(portal::owner_change_match());
}

auto run_connection(Arc<PortalClientState> state, dbusto::Connected bus) -> async::coro<empty> {
    auto connection = rstd::move(bus.connection);
    auto driver = async::AbortOnDropHandle(async::spawn(rstd::move(bus.driver).run()));
    auto subscribed = co_await async::select(state->stop.notified(), async::into_future(subscribe(connection)));
    auto error = DesktopPortalError::Unavailable;
    if (subscribed.is_right()) {
        auto result = rstd::move(subscribed).unwrap_right();
        if (result.is_ok()) {
            for (;;) {
                {
                    auto locked = state->fields.lock().unwrap();
                    if (locked->closed)
                        break;
                }
                auto paths = start_requests(state, connection);
                if (!paths.is_empty())
                    (void)co_await async::timeout(async::into_future(close_requests(connection.clone(), rstd::move(paths))),
                                                  rstd::time::Duration::from_millis(u64(200)));
                auto ready = co_await async::select(state->changed.notified(), async::into_future(connection.next()));
                if (ready.is_left())
                    continue;
                auto message = rstd::move(ready).unwrap_right();
                if (message.is_err()) {
                    error = portal::bus_error(message.unwrap_err());
                    break;
                }
                if (auto change = portal::desktop_owner_change(*message)) {
                    if (*change != portal::OwnerChange::Acquired)
                        state->disconnected(DesktopPortalError::Unavailable, true);
                    if (*change != portal::OwnerChange::Lost) {
                        auto locked = state->fields.lock().unwrap();
                        if (locked->watch == AppearanceWatch::Waiting)
                            locked->watch = AppearanceWatch::Requested;
                    }
                    continue;
                }
                dispatch_signal(state, rstd::move(message).unwrap());
            }
        } else {
            error = portal::bus_error(result.unwrap_err());
        }
    }
    bool closing;
    {
        auto locked = state->fields.lock().unwrap();
        closing = locked->closed;
    }
    if (closing) {
        Vec<dbusto::Message> messages;
        {
            auto locked = state->fields.lock().unwrap();
            for (auto &op : locked->operations) {
                (void)op.task->finish(Err(DesktopPortalError::Cancelled));
                for (auto &msg : op.task->close_messages())
                    messages.push(rstd::move(msg));
            }
        }
        for (auto &message : messages) {
            message.flags = u8(1);
            (void)co_await connection.send(rstd::move(message));
        }
        (void)co_await async::timeout(async::into_future(close_requests(connection.clone(), take_shutdown_paths(state))),
                                      rstd::time::Duration::from_millis(u64(200)));
    } else
        state->disconnected(error);
    (void)co_await connection.close();
    (void)co_await rstd::move(driver);
    co_return empty {};
}

void start_without_bus(const Arc<PortalClientState> &state) {
    bool report {};
    {
        auto locked = state->fields.lock().unwrap();
        if (locked->closed)
            return;
        if (locked->watch == AppearanceWatch::Requested) {
            locked->watch = AppearanceWatch::Off;
            publish_appearance(*locked, Err(DesktopPortalError::Unavailable));
            report = true;
        }
        for (auto &op : locked->operations)
            if (op.action) {
                op.action = None();
                (void)op.task->finish(Err(DesktopPortalError::Unavailable));
            }
        for (auto &request : locked->requests)
            if (request.call)
                (void)async::spawn(issue_request(state.clone(), None(), request.token.clone(), request.call.take().unwrap()));
    }
    if (report)
        (void)state->wake.request();
}

auto portal_worker(Arc<PortalClientState> state) -> async::coro<empty> {
    for (;;) {
        bool have_work;
        {
            auto locked = state->fields.lock().unwrap();
            if (locked->closed)
                break;
            have_work = locked->watch == AppearanceWatch::Requested;
            for (const auto &op : locked->operations)
                have_work |= op.action.is_some();
            for (const auto &request : locked->requests)
                have_work |= request.call.is_some();
        }
        if (!have_work) {
            (void)co_await state->changed.notified();
            continue;
        }
        auto address = rstd::env::var("DBUS_SESSION_BUS_ADDRESS"_str);
        if (address.is_err() || address->is_empty()) {
            start_without_bus(state);
            continue;
        }
        auto opened = co_await async::select(state->stop.notified(), async::into_future(dbusto::connect(address->as_str(), { .negotiate_unix_fd = true })));
        if (opened.is_left())
            break;
        auto bus = rstd::move(opened).unwrap_right();
        if (bus.is_err()) {
            if (bus.unwrap_err().is_Io() || bus.unwrap_err().is_Closed())
                start_without_bus(state);
            else
                state->disconnected(portal::bus_error(bus.unwrap_err()));
            continue;
        }
        (void)co_await run_connection(state.clone(), rstd::move(bus).unwrap());
    }
    co_return empty {};
}
} // namespace

LinuxPortal::LinuxPortal(FrameWaker wake) : state_(Arc<PortalClientState>::make(rstd::move(wake))) {
    // The worker owns its shared state while asynchronous Close is in flight.
    auto worker = rstd::thread::spawn([shared = state_.clone()]() mutable {
        (void)async::block_on(portal_worker(rstd::move(shared)));
    });
    if (worker.is_err())
        state_->fields.lock().unwrap()->failed = true;
}

LinuxPortal::~LinuxPortal() {
    {
        auto locked = state_->fields.lock().unwrap();
        locked->closed = true;
    }
    (void)state_->stop.notifier().notify();
    (void)state_->changed.notifier().notify();
}

auto LinuxPortal::watch_appearance() -> Result<empty, DesktopPortalError> {
    {
        auto locked = state_->fields.lock().unwrap();
        if (locked->failed || locked->closed)
            return Err(DesktopPortalError::Unavailable);
        if (locked->watch != AppearanceWatch::Off && locked->watch != AppearanceWatch::Waiting)
            return Ok(empty {});
        locked->watch = AppearanceWatch::Requested;
    }
    (void)state_->changed.notifier().notify();
    return Ok(empty {});
}

auto LinuxPortal::choose_files(Serial id, String parent, FileChooserOptions options) -> Result<empty, DesktopPortalError> {
    auto token = secure_token();
    if (token.is_err())
        return Err(token.unwrap_err());
    auto call = portal::file_chooser_call(parent.as_str(), token->as_str(), options);
    if (call.is_err())
        return Err(call.unwrap_err());
    return state_->enqueue(id, RequestKind::Files, rstd::move(token).unwrap(), { rstd::move(call).unwrap(), options.mode == FileChooserMode::Directory ? 3u : 0u });
}

auto LinuxPortal::open_uri(Serial id, String parent, OpenUriOptions options) -> Result<empty, DesktopPortalError> {
    auto token = secure_token();
    if (token.is_err())
        return Err(token.unwrap_err());
    auto call = portal::open_uri_call(parent.as_str(), token->as_str(), options);
    if (call.is_err())
        return Err(call.unwrap_err());
    return state_->enqueue(id, RequestKind::Uri, rstd::move(token).unwrap(), { rstd::move(call).unwrap(), options.ask ? 3u : 0u, {}, {}, options.ask ? String::make() : rstd::move(options.uri) });
}

auto LinuxPortal::open_path(Serial id, String parent, OpenPath target) -> Result<empty, DesktopPortalError> {
    auto valid = validate_local_path(target.path.as_path());
    if (!valid)
        return Err(valid.unwrap_err());
    auto token = secure_token();
    if (!token)
        return Err(token.unwrap_err());
    const auto version = target.action == DesktopPathAction::Reveal ? 3u : 2u;
    return state_->enqueue(id, RequestKind::Uri, rstd::move(token).unwrap(), { {}, version, Some(rstd::move(target)), rstd::move(parent) });
}

auto LinuxPortal::submit(Serial id, String parent, PortalAction action) -> DesktopResult {
    auto seed = secure_token();
    if (!seed)
        return Err(seed.unwrap_err());
    {
        auto locked = state_->fields.lock().unwrap();
        if (locked->closed || locked->failed)
            return Err(DesktopPortalError::Unavailable);
        if (!id)
            return Err(DesktopPortalError::InvalidArgument);
        if (locked->operations.len() + locked->requests.len() + locked->events.len() >= max_requests || locked->contains(id))
            return Err(DesktopPortalError::Busy);
        auto task = Arc<portal::Task>::make(id, state_->wake, rstd::move(*seed), action.is_ScreenCast() || action.is_Location());
        locked->operations.push({ rstd::move(task), rstd::move(parent), Some(rstd::move(action)) });
    }
    (void)state_->changed.notifier().notify();
    return Ok(empty {});
}
auto LinuxPortal::contains(Serial id) const -> bool {
    return state_->fields.lock().unwrap()->contains(id);
}
auto LinuxPortal::cancel(Serial id) -> bool {
    bool cancelled {};
    {
        auto locked = state_->fields.lock().unwrap();
        for (auto &op : locked->operations)
            if (op.task->id == id)
                return op.task->finish(Err(DesktopPortalError::Cancelled));
        for (auto &request : locked->requests)
            if (request.id == id && !request.cancelled) {
                request.cancelled = true;
                locked->events.push(request_error(request, DesktopPortalError::Cancelled));
                cancelled = true;
                break;
            }
    }
    if (!cancelled)
        return false;
    (void)state_->changed.notifier().notify();
    (void)state_->wake.request();
    return true;
}

auto LinuxPortal::take_events() -> Vec<DesktopEvent> {
    auto locked = state_->fields.lock().unwrap();
    auto events = rstd::exchange(locked->events, Vec<DesktopEvent>::make());
    locked->operations.retain([&](const Operation &op) {
        return !op.task->take(events);
    });
    return events;
}
} // namespace vui::host::detail
