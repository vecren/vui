module vui.host:platform.linux.notification;
import :desktop;
import dbusto;
import rstd;
import vui;
using namespace rstd::prelude;

namespace vui::host::detail {
struct NotificationCommand {
    Serial id {};
    Option<DesktopNotification> notification;
    auto service() const -> DesktopService {
        return notification ? DesktopService::Notification : DesktopService::NotificationRemoval;
    }
};

class LinuxNotifications {
    struct Action {
        Serial id;
        bool reply;
    };
    struct Visible {
        Serial id, generation;
        String owner;
        Vec<Action> actions;
    };
    Vec<Visible> visible_;

  public:
    static auto validate(const DesktopNotification &) -> DesktopResult;
    auto send(const dbusto::Connection &, NotificationCommand &) -> rstd::async::coro<DesktopResult>;
    auto receive(const dbusto::Message &) const -> Option<DesktopEvent>;
    void disconnect(Vec<DesktopEvent> &events, DesktopPortalError error);
};
}
