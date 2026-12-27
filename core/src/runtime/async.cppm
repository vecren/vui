module vui:runtime.async;
import :runtime.delivery;
import :runtime.wakeup;
import rstd;
#if !__is_target_os(unknown)
using namespace rstd::prelude;

namespace vui::detail {
struct UiTasks {
    Option<rstd::async::Runtime> local, background;
    Option<UiReceiver<rstd::async::ExecutorJob>> receiver;
    Option<FrameWaker> interrupt;
    rstd::async::RuntimeTurn turn;
};
} // namespace vui::detail
#endif
