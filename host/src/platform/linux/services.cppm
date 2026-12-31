module vui.host:platform.linux.services;
import rstd;
import vui;
import :desktop;
using namespace rstd::prelude;

namespace vui::host::detail {
struct ServiceWorker;
struct Registration;
class LinuxServices {
    rstd::sync::Arc<ServiceWorker> worker_;
    Vec<rstd::sync::Arc<Registration>> active_;
    auto queue_notification(Serial id, Option<DesktopNotification> notification) -> DesktopResult;
    auto start(rstd::sync::Arc<Registration> job) -> DesktopResult;

  public:
    explicit LinuxServices(FrameWaker wake);
    ~LinuxServices();
    LinuxServices(const LinuxServices &) = delete;
    auto operator=(const LinuxServices &) -> LinuxServices & = delete;
    auto tray(TrayOptions options) -> DesktopResult;
    auto shortcut(Serial id, GlobalShortcut shortcut, String parent) -> DesktopResult;
    auto notify(Serial id, DesktopNotification notification) -> DesktopResult;
    auto remove_notification(Serial id) -> DesktopResult;
    auto configure_shortcut(Serial id, String parent) -> DesktopResult;
    auto remove(DesktopService service, Serial id) -> DesktopResult;
    void take_events(Vec<DesktopEvent> &out);
};
} // namespace vui::host::detail
