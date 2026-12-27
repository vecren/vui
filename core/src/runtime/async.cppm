module vui:runtime.async;
import :runtime.delivery;
import rstd;
#if !__is_target_os(unknown)
using namespace rstd::prelude;

namespace vui::detail {
struct UiTasks {
    Option<rstd::async::Runtime> local, background;
    Option<UiReceiver<rstd::async::ExecutorJob>> receiver;
    rstd::async::RuntimeTurn turn;
};
} // namespace vui::detail
#endif
