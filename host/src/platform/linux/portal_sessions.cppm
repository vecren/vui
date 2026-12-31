module vui.host:platform.linux.portal_sessions;
import :platform.linux.portal_task;
import :desktop;
import rstd;
namespace vui::host::detail::portal {
auto screen_cast(Context &, const ScreenCastOptions &) -> async::coro<DesktopResult>;
auto location(Context &, const LocationOptions &) -> async::coro<DesktopResult>;
}
