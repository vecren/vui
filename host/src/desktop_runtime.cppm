module;
#if defined(__APPLE__)
#include "platform/macos/native.hpp"
#endif
export module vui.host:desktop_runtime;
export import :desktop_request;
import :desktop;
#if defined(__linux__) && !defined(__ANDROID__)
import :platform.linux.services;
#endif
import vui;
import rstd;
using namespace rstd::prelude;
using rstd::rc::Rc;
using rstd::rc::Weak;
using rstd::rc::make_rc;

export namespace vui::host {
class Window;
namespace detail {
struct ShellObserver {
    bool active { true };
    Box<dyn<rstd::FnMut<void(const DesktopEvent &)>>> emit;
};

struct ShellBinding {
    DesktopService service;
    Serial id;
    Serial generation {};
#if !defined(__linux__) || defined(__ANDROID__)
    Option<TrayOptions> tray;
    Option<GlobalShortcut> shortcut;

    auto install(Window &window) const -> DesktopResult;
    void uninstall(Window &window) const;
#endif
};

struct DesktopShell {
    Vec<Window *> windows;
    Serial generation {};
    Vec<Rc<ShellBinding>> bindings;
    Vec<Rc<ShellObserver>> observers;
    Vec<DesktopEvent> notices;
    auto target() const -> Window * { return windows.is_empty() ? nullptr : windows[usize()]; }

#if defined(__linux__) && !defined(__ANDROID__)
    using Signal = rstd::sync::Mutex<FrameWaker>;
    Option<rstd::sync::Arc<Signal>> wake;
    Option<Box<LinuxServices>> worker;
    auto services() -> LinuxServices &;
#elif defined(__APPLE__)
    ffi::MacosNotifications notifications;
    auto notify(Serial id, const DesktopNotification &notification) -> DesktopResult;
    auto withdraw(Serial id) -> DesktopResult;
#endif

    auto binding(DesktopService service, Serial id) const -> Rc<ShellBinding>;
    void forget(const ShellBinding *item);
    void remove(const ShellBinding *item);
    auto publish(const DesktopEvent &event, Serial boundary) -> bool;
};
}
class DesktopRuntime {
    friend class Window;
    Rc<detail::DesktopShell> shell_;
    explicit DesktopRuntime(Rc<detail::DesktopShell> shell) : shell_(rstd::move(shell)) {}
    void detach(Window &window);
    auto dispatch(Window &window, const Vec<DesktopEvent> &events) -> bool;
    using Observer = Box<dyn<rstd::FnMut<void(const DesktopEvent &)>>>;
    auto subscribe(Observer observer) const -> DesktopLease;

  public:
    DesktopRuntime();
    auto attach(Window &window) const -> DesktopResult;
    auto tray(TrayOptions options) const -> DesktopOutcome<DesktopLease>;
    auto shortcut(Serial id, GlobalShortcut options) const -> DesktopOutcome<DesktopLease>;
    auto configure_shortcut(Serial id) const -> DesktopResult;
    auto notify(Serial id, DesktopNotification notification) const -> DesktopResult;
    auto remove_notification(Serial id) const -> DesktopResult;
    template <class F>
    auto observe(F callback) const -> DesktopLease {
        return subscribe(Observer::make(rstd::move(callback)));
    }
};

}
