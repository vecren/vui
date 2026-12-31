module vui.host;
import :desktop;
import :desktop_request;
import :desktop_services;
import :window;
import rstd;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;
using rstd::rc::make_rc;

namespace vui::host {
using detail::DesktopState;
using detail::DesktopRoute;
using detail::DesktopListener;

auto Window::desktop() -> Desktop {
    if (desktop_closed_ || backend() == WindowBackend::Automatic)
        return {};
    if (!desktop_) {
        desktop_ = make_rc<DesktopState>();
        desktop_.get()->window = this;
    }
    return Desktop(desktop_);
}

void Window::close_desktop() {
    desktop_closed_ = true;
    if (desktop_) {
        auto state = rstd::move(desktop_);
        auto shell = rstd::move(state.get()->shell);
        state.get()->close();
        if (shell)
            DesktopRuntime(rstd::move(shell)).detach(*this);
    }
}

auto Window::deliver_desktop(WindowEvents events) -> Result<WindowEvents, gpu::Error> {
    if (!desktop_ && !desktop_closed_)
        for (const auto &event : events.desktop)
            if (event.is_Appearance()) {
                (void)desktop();
                break;
            }
    auto state = desktop_.clone();
    if (!state)
        return Ok(rstd::move(events));
    // A callback can submit another request while this native batch is being drained.
    const Serial boundary = state->next;
    if (auto shell = state->shell.clone())
        if (DesktopRuntime(rstd::move(shell)).dispatch(*this, events.desktop))
            events.application_wake = true;
    if (state->routes.is_empty()) {
        for (auto &event : events.desktop)
            if (event.is_Appearance() || event.is_FileDrop())
                state.get()->dispatch(event);
    } else if (!events.desktop.is_empty()) {
        Vec<DesktopEvent> remaining;
        for (auto &event : events.desktop) {
            if (!state->window)
                break;
            auto id = event.request_id();
            if ((!id || id > boundary) && state.get()->dispatch(event))
                events.application_wake = true;
            else
                remaining.push(rstd::move(event));
        }
        events.desktop = rstd::move(remaining);
    }
    return Ok(rstd::move(events));
}

void DesktopState::close() {
    window = nullptr;
    auto pending = rstd::exchange(routes, Vec<Rc<DesktopRoute>> {});
    auto observers = rstd::exchange(listeners, Vec<Rc<DesktopListener>> {});
    for (auto &entry : pending)
        if (!entry->cancelled)
            (*entry.get()->fail)(DesktopError::Unavailable, true);
}

void DesktopState::cancel(Serial id) {
    for (auto &slot : routes) {
        if (slot->id != id || slot->cancelled)
            continue;
        auto route = slot.clone();
        route.get()->cancelled = true;
        if (window)
            (void)window->cancel_desktop_request(id);
        // Keep the ID reserved until the native terminal event, even if cancellation lost the race.
        (*route.get()->fail)(DesktopError::Cancelled, false);
        return;
    }
}

auto DesktopState::dispatch(DesktopEvent &event) -> bool {
    if (auto id = event.request_id()) {
        for (usize i; i < routes.len(); ++i) {
            if (routes.as_slice()[i]->id != id)
                continue;
            auto route = routes.as_slice()[i].clone();
            if (!event.is_Update() || event.as_Update().update.is_Finished())
                routes.remove(i);
            if (!route->cancelled)
                (*route.get()->receive)(rstd::move(event));
            return true;
        }
        return false;
    }
    if (!event.is_Appearance() && !event.is_FileDrop())
        return false;
    const auto kind = event.is_Appearance() ? DesktopListener::Kind::Appearance : DesktopListener::Kind::Drop;
    if (event.is_Appearance()) {
        const auto &value = event.as_Appearance().result;
        if (value)
            appearance = Some(DesktopAppearance(*value));
        else {
            watching = false;
            appearance = None();
        }
    }
    Vec<Rc<DesktopListener>> targets;
    for (auto &listener : listeners)
        if (listener->kind == kind)
            targets.push(listener.clone());
    for (auto &listener : targets)
        if (window && listener->active)
            (*listener.get()->receive)(event);
    // Passive observers share broadcasts with the raw event loop.
    return false;
}

void DesktopState::unsubscribe(DesktopListener *target) {
    target->active = false;
    listeners.retain([](const auto &listener) {
        return listener->active;
    });
    if (target->kind == DesktopListener::Kind::Drop && dropping) {
        for (const auto &listener : listeners)
            if (listener->kind == DesktopListener::Kind::Drop)
                return;
        if (window)
            (void)window->set_file_drop(false);
        dropping = false;
    }
}

auto Desktop::listen(DesktopListener listener) const -> DesktopOutcome<DesktopLease> {
    auto owner = state_.clone();
    if (!owner || !owner->window)
        return Err(DesktopError::Unavailable);
    auto &state = *owner.get();
    auto kind = listener.kind;
    if (kind == DesktopListener::Kind::Drop && !state.dropping) {
        auto result = state.window->set_file_drop(true);
        if (!result)
            return Err(result.unwrap_err());
        state.dropping = true;
    }
    if (kind == DesktopListener::Kind::Appearance && !state.watching) {
        auto result = state.window->watch_desktop_appearance();
        if (!result)
            return Err(result.unwrap_err());
        state.watching = true;
    }
    auto item = make_rc<DesktopListener>(rstd::move(listener));
    state.listeners.push(item.clone());
    if (kind == DesktopListener::Kind::Appearance && state.appearance) {
        auto event = DesktopEvent::Appearance(Ok(DesktopAppearance(*state.appearance)));
        (*item.get()->receive)(event);
    }
    return Ok(DesktopLease([weak = owner.downgrade(), target = item.downgrade()] {
        auto state = weak.upgrade();
        auto listener = target.upgrade();
        if (state && listener)
            state->get()->unsubscribe(listener->get());
    }));
}

auto Desktop::capabilities() const -> DesktopCapabilities {
    return available() ? state_->window->desktop_capabilities() : DesktopCapabilities {};
}

namespace {
auto cancellation(Weak<DesktopState> weak, Serial id) -> DesktopLease {
    return DesktopLease([weak, id] {
        if (auto owner = weak.upgrade())
            owner->get()->cancel(id);
    });
}

template <class T, class Submit, class Receiver>
auto start(Rc<DesktopState> owner, Submit submit, Receiver receiver,
           Rc<detail::DesktopStream> stream = {}) -> DesktopRequest<T> {
    if (!owner || !owner->window)
        return DesktopRequest<T>::ready(Err(DesktopError::Unavailable));
    auto &state = *owner.get();
    if (!state.next)
        return DesktopRequest<T>::ready(Err(DesktopError::Busy));
    const auto id = state.next--;
    DesktopPromise<T> promise;
    auto request = promise.request(cancellation(owner.downgrade(), id));
    auto receive = [promise, receiver = rstd::move(receiver), weak = owner.downgrade(), id](DesktopEvent event) mutable {
        receiver(promise, rstd::move(event), weak, id);
    };
    auto fail = [promise, stream](DesktopError error, bool closing) mutable {
        if (closing) {
            promise.disconnect();
            if (stream) {
                stream->reader.disconnect();
                stream->done.disconnect();
            }
        }
        if (stream)
            stream.get()->finish(Err(error));
        promise.finish(Err(error));
    };
    auto entry = make_rc<DesktopRoute>(DesktopRoute { id, false, Box<dyn<rstd::FnMut<void(DesktopEvent)>>>::make(rstd::move(receive)), Box<dyn<rstd::FnMut<void(DesktopError, bool)>>>::make(rstd::move(fail)) });
    state.routes.push(entry.clone());
    auto result = submit(*state.window, id);
    if (!result) {
        state.routes.retain([id](const auto &route) {
            return route->id != id;
        });
        (*entry.get()->fail)(result.unwrap_err(), false);
    }
    return request;
}

auto uri(Rc<DesktopState> owner, auto submit) -> DesktopRequest<empty> {
    return start<empty>(rstd::move(owner), rstd::move(submit), [](auto promise, DesktopEvent event, auto, Serial) {
        promise.finish(rstd::move(event.as_Uri().result));
    });
}

template <class T>
auto action(Rc<DesktopState> owner, DesktopAction command) -> DesktopRequest<T> {
    return start<T>(rstd::move(owner), [&](Window &window, Serial id) {
        return window.request_desktop(id, rstd::move(command));
    },
                    [payload = Option<T> {}](auto promise, DesktopEvent event, auto, Serial) mutable {
                        auto &update = event.as_Update().update;
                        if (update.is_Finished()) {
                            auto &result = update.as_Finished().result;
                            if (!result)
                                promise.finish(Err(result.unwrap_err()));
                            else if constexpr (rstd::mtp::same_as<T, empty>)
                                promise.finish(Ok(empty {}));
                            else if (payload)
                                promise.finish(Ok(rstd::move(*payload)));
                            else
                                promise.finish(Err(DesktopError::Failed));
                        } else if constexpr (rstd::mtp::same_as<T, String>) {
                            if (update.is_Screenshot())
                                payload = Some(rstd::move(update.as_Screenshot().uri));
                        } else if constexpr (rstd::mtp::same_as<T, DesktopAccount>) {
                            if (update.is_Account()) {
                                auto &user = update.as_Account();
                                payload = Some(DesktopAccount { rstd::move(user.id), rstd::move(user.name), rstd::move(user.image) });
                            }
                        }
                    });
}
}

auto Desktop::choose_files(FileChooserOptions options) const -> DesktopRequest<Vec<String>> {
    return start<Vec<String>>(state_, [&](Window &window, Serial id) {
        return window.request_file_chooser(id, rstd::move(options));
    },
                              [](auto promise, DesktopEvent event, auto, Serial) {
                                  promise.finish(rstd::move(event.as_Files().result));
                              });
}
auto Desktop::open_uri(OpenUriOptions options) const -> DesktopRequest<empty> {
    return uri(state_, [&](Window &window, Serial id) {
        return window.request_open_uri(id, rstd::move(options));
    });
}
auto Desktop::open_file(rstd::path::PathBuf path) const -> DesktopRequest<empty> {
    return uri(state_, [&](Window &window, Serial id) {
        return window.request_open_file(id, rstd::move(path));
    });
}
auto Desktop::open_folder(rstd::path::PathBuf path) const -> DesktopRequest<empty> {
    return uri(state_, [&](Window &window, Serial id) {
        return window.request_open_folder(id, rstd::move(path));
    });
}
auto Desktop::reveal_item(rstd::path::PathBuf path) const -> DesktopRequest<empty> {
    return uri(state_, [&](Window &window, Serial id) {
        return window.request_reveal_item(id, rstd::move(path));
    });
}
auto Desktop::menu(Point point, NativeMenu menu) const -> DesktopRequest<Serial> {
    return start<Serial>(state_, [&](Window &window, Serial id) {
        return window.show_native_menu(id, point, menu);
    },
                         [](auto promise, DesktopEvent event, auto, Serial) {
                             auto item = event.as_MenuAction().action;
                             if (item)
                                 promise.finish(Ok(Serial(item)));
                             else
                                 promise.finish(Err(DesktopError::Cancelled));
                         });
}
auto Desktop::account(String reason) const -> DesktopRequest<DesktopAccount> {
    return action<DesktopAccount>(state_, DesktopAction::Account(rstd::move(reason)));
}
auto Desktop::screenshot(bool interactive) const -> DesktopRequest<String> {
    return action<String>(state_, DesktopAction::Screenshot(interactive));
}
auto Desktop::operation(DesktopAction command) const -> DesktopRequest<empty> {
    return action<empty>(state_, rstd::move(command));
}
auto Desktop::print_pdf(String title, Vec<u8> data) const -> DesktopRequest<empty> {
    return operation(DesktopAction::Print(rstd::move(title), rstd::move(data)));
}
auto Desktop::print_file(String title, rstd::path::PathBuf path) const -> DesktopRequest<empty> {
    return operation(DesktopAction::PrintFile(rstd::move(title), rstd::move(path)));
}
auto Desktop::request_access(DesktopDevice device) const -> DesktopRequest<empty> {
    return operation(DesktopAction::Device(device));
}
#if defined(__linux__) && !defined(__ANDROID__)
auto Desktop::install_launcher(String name, Vec<u8> icon, String id, String entry, String target) const -> DesktopRequest<empty> {
    return operation(DesktopAction::InstallLauncher(rstd::move(name), rstd::move(icon), rstd::move(id), rstd::move(entry), rstd::move(target)));
}
auto Desktop::uninstall_launcher(String id) const -> DesktopRequest<empty> {
    return operation(DesktopAction::UninstallLauncher(rstd::move(id)));
}
#endif

void detail::DesktopStream::finish(DesktopResult result) {
    if (terminal)
        return;
    terminal = Some(rstd::move(result));
    if (*terminal) {
        reader.finish(Ok(None<LocationFix>()));
        done.finish(Ok(empty {}));
    } else {
        auto error = terminal->as_ref().unwrap_err();
        reader.finish(Err(error));
        done.finish(Err(error));
    }
}

auto DesktopSession::finished() -> DesktopRequest<empty> {
    auto &s = stream();
    if (s.terminal) {
        if (*s.terminal)
            return DesktopRequest<empty>::ready(Ok(empty {}));
        return DesktopRequest<empty>::ready(Err(s.terminal->as_ref().unwrap_err()));
    }
    if (s.done.pending())
        return DesktopRequest<empty>::ready(Err(DesktopError::Busy));
    return s.done.request();
}

auto LocationSession::next() -> DesktopRequest<Option<LocationFix>> {
    using Request = DesktopRequest<Option<LocationFix>>;
    auto &s = stream();
    if (s.last)
        return Request::ready(Ok(s.last.take()));
    if (s.terminal) {
        if (*s.terminal)
            return Request::ready(Ok(None<LocationFix>()));
        return Request::ready(Err(s.terminal->as_ref().unwrap_err()));
    }
    if (s.reader.pending())
        return Request::ready(Err(DesktopError::Busy));
    return s.reader.request();
}

namespace {
template <class T>
auto session_request(Rc<DesktopState> owner, DesktopAction command) -> DesktopRequest<T> {
    auto stream = make_rc<detail::DesktopStream>();
    return start<T>(rstd::move(owner), [&](Window &window, Serial id) {
        return window.request_desktop(id, rstd::move(command));
    },
                    [stream, started = false](auto promise, DesktopEvent event, auto weak, Serial id) mutable {
                        auto &update = event.as_Update().update;
                        if (update.is_Finished()) {
                            auto &result = update.as_Finished().result;
                            if (!started)
                                promise.finish(Err(result ? DesktopError::Failed : result.as_ref().unwrap_err()));
                            stream.get()->finish(rstd::move(result));
                            return;
                        }
                        if constexpr (rstd::mtp::same_as<T, LocationSession>) {
                            if (update.is_Location()) {
                                auto fix = Some(rstd::move(update.as_Location().fix));
                                if (stream->reader.pending())
                                    stream->reader.finish(Ok(rstd::move(fix)));
                                else
                                    stream.get()->last = rstd::move(fix);
                                return;
                            }
                            if (!update.is_LocationStarted())
                                return;
                        } else if constexpr (rstd::mtp::same_as<T, DesktopSession>) {
                            if (!update.is_Inhibited())
                                return;
                        }
                        if (started)
                            return;
#if defined(__linux__) && !defined(__ANDROID__)
                        if constexpr (rstd::mtp::same_as<T, ScreenCastSession>) {
                            if (!update.is_ScreenCast())
                                return;
                            started = true;
                            auto &cast = update.as_ScreenCast();
                            promise.finish(Ok(ScreenCastSession { DesktopSession(stream, cancellation(weak, id)), rstd::move(cast.streams), rstd::move(cast.remote) }));
                        } else
#endif
                        {
                            started = true;
                            promise.finish(Ok(T(stream, cancellation(weak, id))));
                        }
                    },
                    stream);
}
}

auto Desktop::inhibit(unsigned flags, String reason) const -> DesktopRequest<DesktopSession> {
    return session_request<DesktopSession>(state_, DesktopAction::Inhibit(flags, rstd::move(reason)));
}
auto Desktop::location(LocationOptions options) const -> DesktopRequest<LocationSession> {
    return session_request<LocationSession>(state_, DesktopAction::Location(rstd::move(options)));
}
#if defined(__linux__) && !defined(__ANDROID__)
auto Desktop::screen_cast(ScreenCastOptions options) const -> DesktopRequest<ScreenCastSession> {
    return session_request<ScreenCastSession>(state_, DesktopAction::ScreenCast(rstd::move(options)));
}
#endif
} // namespace vui::host
