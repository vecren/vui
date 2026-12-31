module vui.host:platform.linux.portal_actions;
import :platform.linux.portal_task;
import :desktop;
import rstd;
namespace vui::host::detail::portal {
auto action(Context &, const PortalAction &) -> async::coro<DesktopResult>;
}
