module vui.host;
import :desktop;
import :desktop_runtime;
import :desktop_services;
import :window;
#if defined(__linux__) && !defined(__ANDROID__)
import :platform.linux.services;
#endif
import rstd;
import vui;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::make_rc;

namespace vui::host {

using detail::DesktopShell;
using detail::ShellBinding;
#if defined(__linux__) && !defined(__ANDROID__)
auto detail::DesktopShell::services() -> LinuxServices & {
    if (!worker) {
        wake = Some(rstd::sync::Arc<Signal>::make(target()->event_waker().unwrap()));
        worker = Some(Box<LinuxServices>::make(FrameWaker::make([slot = wake->clone()] {
            return slot->lock().unwrap()->request();
        })));
    }
    return **worker;
}
#else
auto detail::ShellBinding::install(Window &window) const -> DesktopResult {
    if (tray) {
        TrayOptions copy { tray->title.clone(), tray->icon_name.clone() };
        for (const auto &item : tray->menu.items)
            copy.menu.items.push({ item.id, item.label.clone(), item.enabled, item.checked });
        return window.set_system_tray(rstd::move(copy));
    }
    return window.register_global_shortcut(id, { shortcut->description.clone(), shortcut->key, shortcut->modifiers });
}
void detail::ShellBinding::uninstall(Window &window) const {
    if (tray)
        (void)window.remove_system_tray();
    else
        (void)window.unregister_global_shortcut(id);
}
#endif
DesktopRuntime::DesktopRuntime() : shell_(make_rc<DesktopShell>()) {}

auto DesktopRuntime::attach(Window &window) const -> DesktopResult {
    if (!window.desktop().available())
        return Err(DesktopError::Unavailable);
    auto &owner = window.desktop_.get()->shell;
    if (owner && owner.get() != shell_.get())
        return Err(DesktopError::Busy);
    if (!owner) {
        owner = shell_;
        owner.get()->windows.push(&window);
    }
    return Ok(empty {});
}

void DesktopRuntime::detach(Window &window) {
    auto &state = *shell_.get();
    bool primary = state.target() == &window;
    state.windows.retain([&](auto other) {
        return other != &window;
    });
    if (!primary)
        return;
    auto next = state.target();
#if defined(__linux__) && !defined(__ANDROID__)
    if (state.worker) {
        if (next)
            *(*state.wake)->lock().unwrap() = next->event_waker().unwrap();
        else {
            state.worker = None();
            state.wake = None();
        }
    }
#else
    for (const auto &item : state.bindings) {
        item->uninstall(window);
        if (next) {
            auto installed = item->install(*next);
            if (!installed)
                state.notices.push(DesktopEvent::Service(item->service, item->id, rstd::move(installed)));
        }
    }
#endif
    if (next)
        (void)next->event_waker().unwrap().request();
    else {
#if defined(__APPLE__)
        state.notifications.close();
#endif
        state.bindings.clear();
        state.notices.clear();
        auto observers = rstd::exchange(state.observers, Vec<Rc<detail::ShellObserver>> {});
        for (auto &observer : observers)
            observer.get()->active = false;
    }
}

auto DesktopShell::binding(DesktopService service, Serial id) const -> Rc<ShellBinding> {
    for (const auto &item : bindings)
        if (item->service == service && item->id == id)
            return item.clone();
    return {};
}

void DesktopShell::forget(const ShellBinding *item) {
    bindings.retain([item](const auto &other) {
        return other.get() != item;
    });
}

void DesktopShell::remove(const ShellBinding *item) {
    if (binding(item->service, item->id).get() != item)
        return;
#if defined(__linux__) && !defined(__ANDROID__)
    (void)services().remove(item->service, item->id);
#else
    item->uninstall(*target());
    notices.retain([item](const DesktopEvent &event) {
        return !event.is_Service() || event.as_Service().service != item->service || event.as_Service().id != item->id;
    });
#endif
    forget(item);
}

auto DesktopShell::publish(const DesktopEvent &event, Serial boundary) -> bool {
    if (!target())
        return false;
    DesktopService service;
    Serial id {};
    if (event.is_Service()) {
        service = event.as_Service().service;
        id = event.as_Service().id;
    } else if (event.is_TrayAction()) {
        service = DesktopService::Tray;
    } else if (event.is_Shortcut()) {
        service = DesktopService::Shortcut;
        id = event.as_Shortcut().id;
#if defined(__linux__) && !defined(__ANDROID__)
    } else if (event.is_ShortcutReleased()) {
        service = DesktopService::Shortcut;
        id = event.as_ShortcutReleased().id;
    } else if (event.is_ShortcutBinding()) {
        service = DesktopService::Shortcut;
        id = event.as_ShortcutBinding().id;
    } else if (event.is_NotificationAction()) {
        service = DesktopService::Notification;
#endif
    } else {
        return false;
    }
    if (service != DesktopService::Notification && service != DesktopService::NotificationRemoval) {
        auto key = service == DesktopService::ShortcutConfiguration ? DesktopService::Shortcut : service;
        auto current = binding(key, id);
        if (!current || current->generation > boundary)
            return false;
        if (event.is_Service() && !event.as_Service().result && key == service)
            forget(current.get());
    }
    Vec<Rc<ShellObserver>> snapshot;
    for (const auto &observer : observers)
        snapshot.push(observer.clone());
    for (auto &observer : snapshot)
        if (observer->active && target())
            (*observer.get()->emit)(event);
    return true;
}

auto DesktopRuntime::dispatch(Window &window, const Vec<DesktopEvent> &events) -> bool {
    auto &state = *shell_.get();
    if (state.target() != &window)
        return false;
    const auto boundary = state.generation;
    bool delivered = false;
#if defined(__linux__) && !defined(__ANDROID__)
    if (state.worker)
        (*state.worker)->take_events(state.notices);
#else
    for (const auto &event : events) {
        if (event.is_Service() && event.as_Service().service == DesktopService::Notification)
            continue;
        delivered |= state.publish(event, boundary);
    }
#endif
    if (!state.notices.is_empty()) {
        auto notices = rstd::exchange(state.notices, Vec<DesktopEvent> {});
        for (const auto &event : notices)
            delivered |= state.publish(event, boundary);
    }
    return delivered;
}

auto DesktopRuntime::subscribe(Observer observer) const -> DesktopLease {
    auto shell = shell_.clone();
    auto entry = make_rc<detail::ShellObserver>(detail::ShellObserver { true, rstd::move(observer) });
    shell.get()->observers.push(entry.clone());
    return DesktopLease([weak = shell.downgrade(), listener = entry.downgrade()] {
        auto owner = weak.upgrade();
        if (auto slot = listener.upgrade(); owner && slot) {
            slot->get()->active = false;
            owner->get()->observers.retain([](const auto &item) {
                return item->active;
            });
        }
    });
}

namespace {
auto registration(Rc<DesktopShell> shell, Rc<ShellBinding> item, DesktopResult result) -> DesktopOutcome<DesktopLease> {
    if (!result)
        return Err(result.unwrap_err());
    item.get()->generation = ++shell.get()->generation;
    shell.get()->bindings.push(item.clone());
    return Ok(DesktopLease([weak = shell.downgrade(), binding = item.downgrade()] {
        auto state = weak.upgrade();
        auto slot = binding.upgrade();
        if (state && slot)
            state->get()->remove(slot->get());
    }));
}
}

auto DesktopRuntime::tray(TrayOptions options) const -> DesktopOutcome<DesktopLease> {
    auto shell = shell_.clone();
    if (!shell->target())
        return Err(DesktopError::Unavailable);
    if (shell->binding(DesktopService::Tray, 0))
        return Err(DesktopError::Busy);
    auto item = make_rc<ShellBinding>(ShellBinding { DesktopService::Tray, 0 });
#if defined(__linux__) && !defined(__ANDROID__)
    auto valid = detail::validate_tray(options);
    if (!valid)
        return Err(valid.unwrap_err());
    auto result = shell.get()->services().tray(rstd::move(options));
#else
    item.get()->tray = Some(rstd::move(options));
    auto result = item->install(*shell->target());
#endif
    return registration(shell, item, rstd::move(result));
}

auto DesktopRuntime::shortcut(Serial id, GlobalShortcut options) const -> DesktopOutcome<DesktopLease> {
    auto shell = shell_.clone();
    if (!shell->target())
        return Err(DesktopError::Unavailable);
    if (shell->binding(DesktopService::Shortcut, id))
        return Err(DesktopError::Busy);
    auto item = make_rc<ShellBinding>(ShellBinding { DesktopService::Shortcut, id });
#if defined(__linux__) && !defined(__ANDROID__)
    auto valid = detail::validate_shortcut(id, options);
    if (!valid)
        return Err(valid.unwrap_err());
    auto parent = shell->target()->shortcut_parent();
    if (!parent)
        return Err(parent.unwrap_err());
    auto result = shell.get()->services().shortcut(id, rstd::move(options), rstd::move(*parent));
#else
    item.get()->shortcut = Some(rstd::move(options));
    auto result = item->install(*shell->target());
#endif
    return registration(shell, item, rstd::move(result));
}

auto DesktopRuntime::configure_shortcut(Serial id) const -> DesktopResult {
    if (!shell_->target())
        return Err(DesktopError::Unavailable);
#if defined(__linux__) && !defined(__ANDROID__)
    if (!shell_->binding(DesktopService::Shortcut, id))
        return Err(DesktopError::InvalidArgument);
    auto parent = shell_->target()->shortcut_parent();
    if (!parent)
        return Err(parent.unwrap_err());
    return shell_.clone().get()->services().configure_shortcut(id, rstd::move(*parent));
#else
    return Err(DesktopError::Unsupported);
#endif
}

auto DesktopRuntime::notify(Serial id, DesktopNotification notification) const -> DesktopResult {
    if (!shell_->target())
        return Err(DesktopError::Unavailable);
#if defined(__linux__) && !defined(__ANDROID__)
    auto valid = detail::validate_notification(id, notification);
    if (!valid)
        return valid;
    return shell_.clone().get()->services().notify(id, rstd::move(notification));
#elif defined(__APPLE__)
    return shell_.clone().get()->notify(id, notification);
#else
    return shell_->target()->show_notification(id, rstd::move(notification));
#endif
}
auto DesktopRuntime::remove_notification(Serial id) const -> DesktopResult {
    if (!shell_->target())
        return Err(DesktopError::Unavailable);
#if defined(__linux__) && !defined(__ANDROID__)
    if (!id)
        return Err(DesktopError::InvalidArgument);
    return shell_.clone().get()->services().remove_notification(id);
#elif defined(__APPLE__)
    return shell_.clone().get()->withdraw(id);
#else
    return shell_->target()->remove_notification(id);
#endif
}
} // namespace vui::host
