module vui.host;
import :window;
import :platform;
using namespace rstd::prelude;

namespace vui::host {
auto Window::presentation_timing_enabled() const -> bool { return backend() == WindowBackend::Wayland; }

#if !defined(__linux__) || defined(__ANDROID__)
void Window::set_pointer_cursor(Option<PointerCursorState>) {}
#endif

auto Window::timing() const -> FrameTiming {
    auto now = rstd::time::Instant::now().duration_since_epoch().as_nanos().to_primitive();
    return { now > ~Serial {} ? ~Serial {} : Serial(now), {} };
}
} // namespace vui::host
